#include <cmath>
#include <cstring>
#include <fstream>

#include <doctest/doctest.h>

#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

TEST_CASE("rendering::gaussian_splat_shaders_compile" * doctest::description("Compile and reflect GaussianSplatCull.slang and GaussianSplatRender.slang"))
{
    FileLoader vfs(FSLoader::NATIVE);
    Path       assets_dir = Path(__FILE__).parent_path().parent_path().parent_path() / "Engine" / "Assets";
    REQUIRE(vfs.mount("sys://", assets_dir.c_str(), 0).has_value());

    ShaderCache cache(ShaderCacheDescriptor{
        .enabled = false,
    });

    CString inc_arr[] = {"sys://Shaders"};

    SUBCASE("GaussianSplatCull")
    {
        for (CompileTarget target : {
                 CompileTarget::SPIRV,
#ifdef __APPLE__
                 CompileTarget::MSL,
#endif
             }) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"cs_cull_and_key"};
            auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/GaussianSplat/GaussianSplatCull.slang", {}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
        }
    }

    SUBCASE("GaussianSplatRender")
    {
        for (CompileTarget target : {
                 CompileTarget::SPIRV,
#ifdef __APPLE__
                 CompileTarget::MSL,
#endif
             }) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"vs_splat", "fs_splat"};
            auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/GaussianSplat/GaussianSplatRender.slang", {}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
        }
    }
}

TEST_CASE("assets::gaussian_splat_cook_and_load" * doctest::description("Cook synthetic .ply and .splat files into GaussianSplatAsset and reload"))
{
    Path tmp_dir   = fs::temp_directory_path() / "lyra_gsplat_cook_test";
    Path cache_dir = tmp_dir / "caches";
    fs::create_directories(cache_dir);

    FileLoader vfs(FSLoader::NATIVE);
    REQUIRE(vfs.mount("cache://", cache_dir.c_str(), 0).has_value());

    SUBCASE("Binary PLY cook and load (SH degree 0)")
    {
        Path ply_path = tmp_dir / "test.ply";
        {
            std::ofstream out(ply_path, std::ios::binary | std::ios::trunc);
            out << "ply\n";
            out << "format binary_little_endian 1.0\n";
            out << "element vertex 2\n";
            out << "property float x\n";
            out << "property float y\n";
            out << "property float z\n";
            out << "property float f_dc_0\n";
            out << "property float f_dc_1\n";
            out << "property float f_dc_2\n";
            out << "property float opacity\n";
            out << "property float scale_0\n";
            out << "property float scale_1\n";
            out << "property float scale_2\n";
            out << "property float rot_0\n";
            out << "property float rot_1\n";
            out << "property float rot_2\n";
            out << "property float rot_3\n";
            out << "end_header\n";

            const float v0[14] = {1.0f, 2.0f, 3.0f, 0.5f, -0.2f, 0.1f, 0.0f, 0.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
            const float v1[14] = {-1.0f, 0.0f, 2.0f, 0.1f, 0.2f, 0.3f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
            out.write(reinterpret_cast<const char*>(v0), sizeof(v0));
            out.write(reinterpret_cast<const char*>(v1), sizeof(v1));
        }

        nlohmann::json meta;
        meta["guid"] = 123456789ULL;

        auto cooker = GaussianSplatAsset::ply::cooker();
        REQUIRE(cooker.process(meta, ply_path.c_str(), cache_dir.c_str()));
        CHECK(meta["path"] == "gsplats/123456789.gsplat");

        auto  loader = GaussianSplatAsset::loader();
        auto* loaded = static_cast<GaussianSplatAsset*>(loader.load(&vfs, "cache://gsplats/123456789.gsplat"));
        REQUIRE(loaded != nullptr);
        CHECK(loaded->splats.size() == 2);
        CHECK(loaded->sh_degree == 0);
        CHECK(loaded->splats[0].position_radius.x == doctest::Approx(1.0f));
        CHECK(loaded->splats[0].scale_opacity.w == doctest::Approx(0.5f)); // sigmoid(0) == 0.5
        CHECK(loaded->splats[0].scale_opacity.x == doctest::Approx(1.0f)); // exp(0) == 1.0
        loader.unload(loaded);
    }

    SUBCASE("Binary .splat cook and load")
    {
        Path splat_path = tmp_dir / "test.splat";
        {
            std::ofstream out(splat_path, std::ios::binary | std::ios::trunc);
            const float   pos[3]   = {0.5f, -0.5f, 1.5f};
            const float   scale[3] = {0.2f, 0.3f, 0.4f};
            const ubyte   rgba[4]  = {255, 0, 128, 255};
            const ubyte   rot[4]   = {255, 128, 128, 128}; // ~identity (w=1, x=0, y=0, z=0)
            out.write(reinterpret_cast<const char*>(pos), 12);
            out.write(reinterpret_cast<const char*>(scale), 12);
            out.write(reinterpret_cast<const char*>(rgba), 4);
            out.write(reinterpret_cast<const char*>(rot), 4);
        }

        nlohmann::json meta;
        meta["guid"] = 987654321ULL;

        auto cooker = GaussianSplatAsset::splat::cooker();
        REQUIRE(cooker.process(meta, splat_path.c_str(), cache_dir.c_str()));
        CHECK(meta["path"] == "gsplats/987654321.gsplat");

        auto  loader = GaussianSplatAsset::loader();
        auto* loaded = static_cast<GaussianSplatAsset*>(loader.load(&vfs, "cache://gsplats/987654321.gsplat"));
        REQUIRE(loaded != nullptr);
        CHECK(loaded->splats.size() == 1);
        CHECK(loaded->splats[0].position_radius.z == doctest::Approx(1.5f));
        CHECK(loaded->splats[0].scale_opacity.w == doctest::Approx(1.0f));
        loader.unload(loaded);
    }

    fs::remove_all(tmp_dir);
}
