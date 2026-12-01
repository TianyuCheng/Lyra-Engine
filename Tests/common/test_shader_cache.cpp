#include <doctest/doctest.h>
#include <fstream>

#include <Lyra/Assets/Format/ShaderAsset.h>
#include <Lyra/Compiler/ShaderCache.h>

using namespace lyra;

namespace
{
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

    void write_text_file(const Path& path, StringView text)
    {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        f.write(text.data(), static_cast<std::streamsize>(text.size()));
    }
} // namespace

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
    e0.type                     = GPUResourceType::BUFFER;
    e0.binding.index            = 0;
    e0.visibility               = GPUShaderStage::VERTEX | GPUShaderStage::FRAGMENT;
    e0.count                    = 1;
    e0.buffer.type              = GPUBufferBindingType::UNIFORM;
    e0.buffer.min_binding_size  = 128;
    bg0.entries.push_back(e0);

    GPUBindGroupLayoutEntry e1{};
    e1.type                     = GPUResourceType::TEXTURE;
    e1.binding.index            = 1;
    e1.visibility               = GPUShaderStage::FRAGMENT;
    e1.count                    = 1;
    e1.texture.sample_type      = GPUTextureSampleType::FLOAT;
    e1.texture.view_dimension   = GPUTextureViewDimension::x2D;
    e1.texture.multisampled     = false;
    bg0.entries.push_back(e1);
    original.bind_group_layouts.push_back(std::move(bg0));

    REQUIRE(original.valid());

    auto bytes = original.serialize_binary();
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

    StringView entries[] = {"vsmain", "fsmain"};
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
}
