#include <fstream>
#include <doctest/doctest.h>

#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Assets/Format/ShaderAsset.h>

using namespace lyra;

struct TempDirGuard
{
    Path dir;

    explicit TempDirGuard(StringView name)
    {
        dir = fs::temp_directory_path() / String(name);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }

    ~TempDirGuard()
    {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

static void write_text_file(const Path& path, StringView text)
{
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
}

TEST_CASE("ShaderAsset binary serialization round-trip")
{
    ShaderAsset original{};
    original.target         = CompileTarget::MSL;
    original.immediate_size = 64;

    original.entries.push_back(ShaderEntryBlob{
        .entry_point = "vsmain",
        .bytecode    = {0x01, 0x02, 0x03, 0x04},
    });
    original.entries.push_back(ShaderEntryBlob{
        .entry_point = "fsmain",
        .bytecode    = {0xAA, 0xBB, 0xCC},
    });

    ShaderBindGroupLayoutInfo bg0{};
    bg0.label = "SceneBindings";
    GPUBindGroupLayoutEntry e0{};
    e0.type                    = GPUResourceType::BUFFER;
    e0.binding.index           = 0;
    e0.visibility              = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
    e0.count                   = 1;
    e0.buffer.type             = GPUBufferBindingType::UNIFORM;
    e0.buffer.min_binding_size = 128;
    bg0.entries.push_back(e0);

    GPUBindGroupLayoutEntry e1{};
    e1.type                   = GPUResourceType::TEXTURE;
    e1.binding.index          = 1;
    e1.visibility             = GPUShaderStage::FRAGMENT;
    e1.count                  = 1;
    e1.texture.sample_type    = GPUTextureSampleType::FLOAT;
    e1.texture.view_dimension = GPUTextureViewDimension::x2D;
    e1.texture.multisampled   = false;
    bg0.entries.push_back(e1);
    original.bind_group_layouts.push_back(std::move(bg0));

    REQUIRE(original.valid());

    auto bytes  = original.serialize_binary();
    auto parsed = ShaderAsset::deserialize_binary(bytes.data(), bytes.size());
    REQUIRE(parsed.has_value());

    CHECK(parsed->target == CompileTarget::MSL);
    CHECK(parsed->immediate_size == 64);
    REQUIRE(parsed->entries.size() == 2);
    CHECK(parsed->entries[0].entry_point == "vsmain");
    CHECK(parsed->entries[0].bytecode == Vector<uint8_t>{0x01, 0x02, 0x03, 0x04});
    CHECK(parsed->entries[1].entry_point == "fsmain");
    CHECK(parsed->entries[1].bytecode == Vector<uint8_t>{0xAA, 0xBB, 0xCC});

    auto vblob = parsed->find_blob("vsmain");
    REQUIRE(vblob.has_value());
    CHECK(vblob->size == 4);
    CHECK_FALSE(parsed->find_blob("csmain").has_value());

    REQUIRE(parsed->bind_group_layouts.size() == 1);
    CHECK(parsed->bind_group_layouts[0].label == "SceneBindings");
    REQUIRE(parsed->bind_group_layouts[0].entries.size() == 2);
    CHECK(parsed->bind_group_layouts[0].entries[0].type == GPUResourceType::BUFFER);
    CHECK(parsed->bind_group_layouts[0].entries[0].buffer.min_binding_size == 128);
    CHECK(parsed->bind_group_layouts[0].entries[1].type == GPUResourceType::TEXTURE);

    // invalid magic check
    bytes[0] = 0x00;
    CHECK_FALSE(ShaderAsset::deserialize_binary(bytes.data(), bytes.size()).has_value());
}

TEST_CASE("ShaderCache key determinism, include invalidation, and disk store/lookup")
{
    TempDirGuard tmp("lyra_shader_cache_test");
    auto         shader_dir = tmp.dir / "shaders";
    auto         cache_dir  = tmp.dir / "cache";
    fs::create_directories(shader_dir);

    auto header_path = shader_dir / "common.slang";
    auto entry_path  = shader_dir / "main.slang";
    write_text_file(header_path, "static const float K = 1.0;\n");
    write_text_file(entry_path, "#include \"common.slang\"\nfloat4 vsmain() : SV_Position { return K; }\n");

    ShaderCache cache(ShaderCacheDescriptor{
        .cache_dir = cache_dir,
        .read_only = false,
        .enabled   = true,
    });

    CHECK_FALSE(ShaderCache::default_cache_dir().empty());

    StringView           entries[] = {"vsmain", "fsmain"};
    Vector<ShaderDefine> defs_a{
        ShaderDefine{"USE_FOG", "1"},
        ShaderDefine{"USE_BLOOM", "0"},
    };
    Vector<ShaderDefine> defs_b{
        ShaderDefine{"USE_BLOOM", "0"},
        ShaderDefine{"USE_FOG", "1"},
    };

    const auto        path = entry_path.string();
    CompileDescriptor desc_a{.path = path.c_str(), .defines = defs_a};
    CompileDescriptor desc_b{.path = path.c_str(), .defines = defs_b};
    auto              k1 = cache.compute_key(nullptr, CompileTarget::SPIRV, desc_a, entries);
    auto              k2 = cache.compute_key(nullptr, CompileTarget::SPIRV, desc_b, entries);
    auto              k3 = cache.compute_key(nullptr, CompileTarget::MSL, desc_a, entries);

    REQUIRE(k1.has_value());
    REQUIRE(k2.has_value());
    REQUIRE(k3.has_value());
    CHECK(*k1 == *k2);
    CHECK(*k1 != *k3);

    // editing transitive #include invalidates key
    write_text_file(header_path, "static const float K = 2.0;\n");
    auto k4 = cache.compute_key(nullptr, CompileTarget::SPIRV, desc_a, entries);
    REQUIRE(k4.has_value());
    CHECK(*k4 != *k1);

    // store & lookup round-trip
    ShaderAsset asset{};
    asset.target         = CompileTarget::SPIRV;
    asset.immediate_size = 16;
    asset.entries.push_back(ShaderEntryBlob{"vsmain", {0x10, 0x20, 0x30}});

    CHECK_FALSE(cache.lookup(CompileTarget::SPIRV, *k4).has_value());
    REQUIRE(cache.store(CompileTarget::SPIRV, *k4, asset).has_value());

    auto loaded = cache.lookup(CompileTarget::SPIRV, *k4);
    REQUIRE(loaded.has_value());
    CHECK(loaded->immediate_size == 16);
    CHECK(loaded->entries.size() == 1);
    CHECK(loaded->entries[0].bytecode == Vector<uint8_t>{0x10, 0x20, 0x30});

    // read-only cache skips store
    ShaderCache ro_cache(ShaderCacheDescriptor{
        .cache_dir = tmp.dir / "ro_cache",
        .read_only = true,
        .enabled   = true,
    });
    REQUIRE(ro_cache.store(CompileTarget::SPIRV, *k4, asset).has_value());
    CHECK_FALSE(ro_cache.lookup(CompileTarget::SPIRV, *k4).has_value());

    // compile_flags change invalidates key
    ShaderCache debug_cache(ShaderCacheDescriptor{
        .cache_dir     = cache_dir,
        .compile_flags = CompileFlag::DEBUG,
        .enabled       = true,
    });
    auto        k_debug = debug_cache.compute_key(nullptr, CompileTarget::SPIRV, desc_a, entries);
    REQUIRE(k_debug.has_value());
    CHECK(*k_debug != *k4);

    // clear() removes cached entries
    REQUIRE(cache.clear().has_value());
    CHECK_FALSE(cache.lookup(CompileTarget::SPIRV, *k4).has_value());
}

TEST_CASE("ShaderCache keeps same-named shaders in different directories distinct")
{
    TempDirGuard tmp("lyra_shader_cache_paths");
    auto         compiler = Compiler::init({.target = CompileTarget::SPIRV});
    REQUIRE(compiler);
    ShaderCache cache({.cache_dir = tmp.dir / "cache"});

    for (StringView entry : {"first", "second"}) {
        auto path = tmp.dir / String(entry) / "MotionVectors.slang";
        fs::create_directories(path.parent_path());
        write_text_file(path, "[shader(\"compute\")] [numthreads(1, 1, 1)] void " + String(entry) + "() {}");
        StringView entries[] = {entry};
        auto       asset     = ShaderCache::compile(&cache, *compiler, nullptr, CompileTarget::SPIRV, {.path = path.string().c_str()}, entries);
        REQUIRE(asset.has_value());
        CHECK(asset->find_blob(entry).has_value());
    }
}

TEST_CASE("ShaderCache::compile returns complete assets with and without caching")
{
    TempDirGuard tmp("lyra_shader_cache_e2e");
    auto         shader_dir = tmp.dir / "shaders";
    auto         cache_dir  = tmp.dir / "cache";
    fs::create_directories(shader_dir);

    auto shader_path = shader_dir / "tri.slang";
    write_text_file(shader_path, R"(
struct Params { float4 color; };
ParameterBlock<Params> params;

[shader("vertex")]
float4 vsmain(uint vid : SV_VertexID) : SV_Position
{
    float2 pos[3] = { float2(-1, -1), float2(3, -1), float2(-1, 3) };
    return float4(pos[vid], 0.0, 1.0);
}

[shader("fragment")]
float4 fsmain() : SV_Target
{
    return params.color;
}
)");

    auto cdesc   = CompilerDescriptor{};
    cdesc.target = CompileTarget::SPIRV;
    cdesc.flags  = CompileFlag::REFLECT;
    auto comp    = Compiler::init(cdesc);
    REQUIRE(comp.get() != nullptr);

    ShaderCache cache(ShaderCacheDescriptor{
        .cache_dir     = cache_dir,
        .compile_flags = cdesc.flags,
        .enabled       = true,
    });

    StringView        entries[] = {"vsmain", "fsmain"};
    const auto        path      = shader_path.string();
    CompileDescriptor desc{.path = path.c_str()};
    auto              key = cache.compute_key(nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(key.has_value());

    auto uncached = ShaderCache::compile(nullptr, *comp, nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(uncached.has_value());
    CHECK_FALSE(uncached->bind_group_layouts.empty());
    CHECK_FALSE(cache.lookup(CompileTarget::SPIRV, *key).has_value());

    // 1. miss -> compile + reflect + write to disk
    auto first = ShaderCache::compile(&cache, *comp, nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(first.has_value());
    CHECK(first->valid());
    CHECK(first->find_blob("vsmain").has_value());
    CHECK(first->find_blob("fsmain").has_value());
    CHECK_FALSE(first->bind_group_layouts.empty());

    auto expected_file = cache_dir / "spirv" / (*key + ".shader");
    CHECK(fs::exists(expected_file));

    // 2. hit -> deserializes identical ShaderAsset from disk
    auto second = ShaderCache::compile(&cache, *comp, nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(second.has_value());
    CHECK(second->entries.size() == first->entries.size());
    CHECK(second->entries[0].bytecode == first->entries[0].bytecode);
    CHECK(second->entries[1].bytecode == first->entries[1].bytecode);
    CHECK(second->bind_group_layouts.size() == first->bind_group_layouts.size());

    // 3. changing compiler_tag invalidates the cache key even when source/defines/target are identical
    ShaderCache cache_different_tag(ShaderCacheDescriptor{
        .cache_dir     = cache_dir,
        .compiler_tag  = "Slang-different-build-tag",
        .compile_flags = cdesc.flags,
        .enabled       = true,
    });
    auto        key_different_tag = cache_different_tag.compute_key(nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(key_different_tag.has_value());
    CHECK_NE(*key_different_tag, *key);
}

TEST_CASE("ShaderCache restores inline vertex inputs and distinguishes edits in one compiler session")
{
    TempDirGuard       tmp("lyra_shader_cache_inline");
    CompilerDescriptor compiler_desc{.flags = CompileFlag::REFLECT, .target = CompileTarget::SPIRV};
    auto               compiler = Compiler::init(compiler_desc);
    REQUIRE(compiler.get() != nullptr);
    ShaderCache cache({.cache_dir = tmp.dir, .compile_flags = compiler_desc.flags});

    constexpr StringView entries[] = {"vsmain"};
    CompileDescriptor    desc{.source = R"(
struct Vertex { float3 position : POSITION; };
[shader("vertex")]
float4 vsmain(Vertex input) : SV_Position { return float4(input.position, 1.0); }
)"};
    auto                 compile = [&]() {
        auto asset = ShaderCache::compile(&cache, *compiler, nullptr, CompileTarget::SPIRV, desc, entries);
        if (!asset) FAIL(asset.error());
        return std::move(*asset);
    };

    auto uncached = ShaderCache::compile(nullptr, *compiler, nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(uncached.has_value());
    REQUIRE(uncached->vertex_inputs.size() == 1);
    auto first = compile();
    auto key   = cache.compute_key(nullptr, CompileTarget::SPIRV, desc, entries);
    REQUIRE(key.has_value());
    auto cached = cache.lookup(CompileTarget::SPIRV, *key);
    REQUIRE(cached.has_value());
    CHECK(cached->serialize_binary() == first.serialize_binary());
    REQUIRE(cached->vertex_inputs.size() == 1);
    ShaderAttribute attrs[]  = {{"position", 16}};
    auto            resolved = resolve_vertex_attributes(cached->vertex_inputs, attrs);
    REQUIRE(resolved.has_value());
    REQUIRE(resolved->size() == 1);
    CHECK(resolved->front().format == GPUVertexFormat::FLOAT32x3);
    CHECK(resolved->front().shader_location == 0);
    CHECK(StringView(resolved->front().shader_semantic) == "POSITION");
    CHECK(resolved->front().offset == 16);

    desc.module  = "shared_name";
    desc.path    = "shared_name.slang";
    auto named   = compile();
    desc.source  = R"(
struct Vertex { float2 uv : TEXCOORD; };
[shader("vertex")]
float4 vsmain(Vertex input) : SV_Position { return float4(input.uv, 0.0, 1.0); }
)";
    auto changed = compile();
    CHECK(changed.entries.front().bytecode != named.entries.front().bytecode);
    REQUIRE(changed.vertex_inputs.size() == 1);
    CHECK(changed.vertex_inputs.front().name == "uv");
    CHECK_FALSE(resolve_vertex_attributes(changed.vertex_inputs, attrs).has_value());
    CHECK(compile().serialize_binary() == changed.serialize_binary());
}

TEST_CASE("ShaderCache invalidates generated shaders on source and transitive import changes")
{
    TempDirGuard       tmp("lyra_shader_cache_generated");
    auto               dir        = tmp.dir.string();
    CString            includes[] = {dir.c_str()};
    CompilerDescriptor compiler_desc{.flags = CompileFlag::REFLECT, .target = CompileTarget::SPIRV, .includes = includes};
    ShaderCache        cache({.cache_dir = tmp.dir / "cache", .search_dirs = {dir}, .compile_flags = compiler_desc.flags});
    write_text_file(tmp.dir / "Color.slang", "public float value() { return 1.0; }\n");
    write_text_file(tmp.dir / "Surface.slang", "import Color;\npublic float shade() { return value(); }\n");

    auto compile = [&](const String& expression) {
        String source   = "import Surface;\n"
                          "struct Params { float scale; };\n"
                          "ParameterBlock<Params> params;\n"
                          "[shader(\"fragment\")] float fsmain() : SV_Target { return " +
                          expression + "; }";
        auto   compiler = Compiler::init(compiler_desc);
        REQUIRE(compiler.get() != nullptr);
        CompileDescriptor    desc{.module = "generated", .path = "generated.slang", .source = source.c_str()};
        constexpr StringView entries[] = {"fsmain"};
        auto                 asset     = ShaderCache::compile(&cache, *compiler, nullptr, CompileTarget::SPIRV, desc, entries);
        if (!asset) FAIL(asset.error());
        REQUIRE_FALSE(asset->bind_group_layouts.empty());
        CHECK_FALSE(asset->bind_group_layouts.front().entries.empty());
        return asset->entries.at(0).bytecode;
    };

    const String expression = "shade() * params.scale";
    auto         original   = compile(expression);
    CHECK(compile(expression) == original);
    write_text_file(tmp.dir / "Color.slang", "public float value() { return 2.0; }\n");
    auto edited = compile(expression);
    CHECK(edited != original);
    CHECK(compile(expression + " + 1") != edited);
    CHECK(compile(expression) == edited);

    usize artifacts = 0;
    for (const auto& file : fs::directory_iterator(cache.cache_dir() / "spirv")) {
        if (file.path().extension() == ".shader") ++artifacts;
    }
    CHECK(artifacts == 3);
}

TEST_CASE("ShaderCache stores the four procedural SystemTextures compute shaders")
{
    TempDirGuard tmp("lyra_shader_cache_system_textures");
    FileLoader   loader(FSLoader::NATIVE);
    (void)loader.mount("sys://", "Engine/Assets", 0);
    CString includes[] = {"Engine/Assets/Shaders"};
    auto    device     = RHI::get_current_device();
    auto    target     = resolve_compile_target(CompileTarget::AUTO, device.backend());
    auto    compiler   = Compiler::init({.target = target, .includes = includes, .fs_loader = &loader});
    REQUIRE(compiler.get() != nullptr);
    ShaderCache    cache({.cache_dir = tmp.dir, .search_dirs = {"sys://Shaders"}});
    SystemTextures textures;
    REQUIRE(textures.init(device, *compiler, nullptr, &cache, &loader));
    textures.shutdown();

    constexpr StringView entries[] = {"csmain"};
    for (auto path : {"sys://Shaders/LUT/BRDFLut.slang", "sys://Shaders/Sky/Skymap.slang",
             "sys://Shaders/LUT/Checkerboard.slang", "sys://Shaders/LUT/IESProfiles.slang"}) {
        CAPTURE(path);
        auto key = cache.compute_key(&loader, target, {.path = path}, entries);
        REQUIRE(key.has_value());
        auto asset = cache.lookup(target, *key);
        REQUIRE(asset.has_value());
        CHECK(asset->find_blob("csmain").has_value());
    }
}

TEST_CASE("ShaderCache persists and reloads opaque HOST shaders")
{
    TempDirGuard tmp("lyra_shader_cache_host");
    auto         shader_dir = tmp.dir / "shaders";
    auto         cache_dir  = tmp.dir / "cache";
    fs::create_directories(shader_dir);

    auto shader_path = shader_dir / "host_compute.slang";
    write_text_file(shader_path, R"(
RWStructuredBuffer<float> output_buf;

[shader("compute")]
[numthreads(4, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    output_buf[tid.x] = float(tid.x) * 2.0 + 1.0;
}
)");

    auto compiler = Compiler::init({.target = CompileTarget::HOST, .flags = CompileFlag::REFLECT});
    REQUIRE(compiler.get() != nullptr);

    ShaderCache cache(ShaderCacheDescriptor{
        .cache_dir     = cache_dir,
        .compile_flags = CompileFlag::REFLECT,
        .enabled       = true,
    });

    constexpr StringView entries[] = {"csmain"};
    const String         path_str  = shader_path.string();
    CompileDescriptor    desc{.path = path_str.c_str()};

    auto key = cache.compute_key(nullptr, CompileTarget::HOST, desc, entries);
    REQUIRE(key.has_value());
    CHECK_FALSE(cache.lookup(CompileTarget::HOST, *key).has_value());

    // 1. Cold miss -> compiles opaque blob and persists standard .shader artifact
    auto first = ShaderCache::compile(&cache, *compiler, nullptr, CompileTarget::HOST, desc, entries);
    REQUIRE(first.has_value());
    REQUIRE(first->entries.size() == 1);
    CHECK_FALSE(first->entries[0].bytecode.empty());

    auto shader_file = cache_dir / "host" / (*key + ".shader");
    CHECK(fs::exists(shader_file));

    // 2. Warm hit -> deserializes identical opaque ShaderAsset from disk
    auto second = ShaderCache::compile(&cache, *compiler, nullptr, CompileTarget::HOST, desc, entries);
    REQUIRE(second.has_value());
    CHECK(second->entries[0].bytecode == first->entries[0].bytecode);

    // 3. SoftGPU accepts the cached opaque shader blob directly
    auto rhi = RHI::init(RHIDescriptor{.backend = RHIBackend::SOFTGPU});
    REQUIRE(rhi.get() != nullptr);
    auto adapter = rhi->request_adapter(GPUAdapterDescriptor{});
    REQUIRE(adapter.valid());
    auto dev_desc  = GPUDeviceDescriptor{};
    dev_desc.label = "host_cache_test";
    auto device    = adapter.request_device(dev_desc);
    REQUIRE(device.valid());

    auto blob = second->find_blob("csmain");
    REQUIRE(blob.has_value());
    auto sm_desc  = GPUShaderModuleDescriptor{};
    sm_desc.label = "cached_host_cs";
    sm_desc.data  = blob->data;
    sm_desc.size  = blob->size;
    auto sm       = device.create_shader_module(sm_desc);
    REQUIRE(sm.valid());
    sm.destroy();
    rhi.reset();
}
