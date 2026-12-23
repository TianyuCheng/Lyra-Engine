#include <fstream>
#include <doctest/doctest.h>

#include <Lyra/Compiler/ShaderCache.h>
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

    auto k1 = cache.compute_key(nullptr, CompileTarget::SPIRV, entry_path.string(), defs_a, entries);
    auto k2 = cache.compute_key(nullptr, CompileTarget::SPIRV, entry_path.string(), defs_b, entries);
    auto k3 = cache.compute_key(nullptr, CompileTarget::MSL, entry_path.string(), defs_a, entries);

    REQUIRE(k1.has_value());
    REQUIRE(k2.has_value());
    REQUIRE(k3.has_value());
    CHECK(*k1 == *k2);
    CHECK(*k1 != *k3);

    // editing transitive #include invalidates key
    write_text_file(header_path, "static const float K = 2.0;\n");
    auto k4 = cache.compute_key(nullptr, CompileTarget::SPIRV, entry_path.string(), defs_a, entries);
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
    auto        k_debug = debug_cache.compute_key(nullptr, CompileTarget::SPIRV, entry_path.string(), defs_a, entries);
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
        auto       asset     = cache.get_or_compile(*compiler, nullptr, CompileTarget::SPIRV, path.string(), {}, entries);
        REQUIRE(asset.has_value());
        CHECK(asset->find_blob(entry).has_value());
    }
}

TEST_CASE("ShaderCache::get_or_compile compiles, caches, and hits")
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

    StringView entries[] = {"vsmain", "fsmain"};
    auto       key       = cache.compute_key(nullptr, CompileTarget::SPIRV, shader_path.string(), {}, entries);
    REQUIRE(key.has_value());

    // 1. miss -> compile + reflect + write to disk
    auto first = cache.get_or_compile(*comp, nullptr, CompileTarget::SPIRV, shader_path.string(), {}, entries);
    REQUIRE(first.has_value());
    CHECK(first->valid());
    CHECK(first->find_blob("vsmain").has_value());
    CHECK(first->find_blob("fsmain").has_value());
    CHECK_FALSE(first->bind_group_layouts.empty());

    auto expected_file = cache_dir / "spirv" / (*key + ".shader");
    CHECK(fs::exists(expected_file));

    // 2. hit -> deserializes identical ShaderAsset from disk
    auto second = cache.get_or_compile(*comp, nullptr, CompileTarget::SPIRV, shader_path.string(), {}, entries);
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
    auto        key_different_tag = cache_different_tag.compute_key(nullptr, CompileTarget::SPIRV, shader_path.string(), {}, entries);
    REQUIRE(key_different_tag.has_value());
    CHECK_NE(*key_different_tag, *key);
}
