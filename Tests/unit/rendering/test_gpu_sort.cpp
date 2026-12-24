#include <fstream>

#include <doctest/doctest.h>

#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Rendering/GaussianSplat.h>

#include "paths.h"

using namespace lyra;

TEST_CASE("rendering::gpu_sort_shaders_compile" * doctest::description("Compile and reflect Sort/*.slang and Common/Sort.slang"))
{
    FileLoader vfs(FSLoader::NATIVE);
    Path       assets_dir = test::assets_dir();
    REQUIRE(vfs.mount("sys://", assets_dir.c_str(), 0).has_value());

    ShaderCache cache(ShaderCacheDescriptor{
        .enabled = false,
    });

    CString inc_arr[] = {"sys://Shaders"};

    SUBCASE("PrefixSum")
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

            StringView entries[] = {"cs_scan_local", "cs_scan_add"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, &vfs, target, {.path = "sys://Shaders/Sort/PrefixSum.slang"}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
            for (StringView entry : entries) {
                auto blob = compiled->find_blob(entry);
                REQUIRE(blob.has_value());
                CHECK(blob->size > 0);
            }
            CHECK(compiled->bind_group_layouts.size() == 1);
            CHECK(compiled->bind_group_layouts[0].entries.size() == 3);
        }
    }

    SUBCASE("BitonicSort")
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

            StringView entries[] = {"cs_bitonic_local", "cs_bitonic_global"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, &vfs, target, {.path = "sys://Shaders/Sort/BitonicSort.slang"}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
            for (StringView entry : entries) {
                auto blob = compiled->find_blob(entry);
                REQUIRE(blob.has_value());
                CHECK(blob->size > 0);
            }
            CHECK(compiled->bind_group_layouts.size() == 1);
            CHECK(compiled->bind_group_layouts[0].entries.size() == 2);
        }
    }

    SUBCASE("RadixSort")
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

            StringView entries[] = {"cs_histogram", "cs_scatter"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, &vfs, target, {.path = "sys://Shaders/Sort/RadixSort.slang"}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
            for (StringView entry : entries) {
                auto blob = compiled->find_blob(entry);
                REQUIRE(blob.has_value());
                CHECK(blob->size > 0);
            }
            CHECK(compiled->bind_group_layouts.size() == 1);
            CHECK(compiled->bind_group_layouts[0].entries.size() == 5);
        }
    }

    SUBCASE("Common.Sort module")
    {
        Path tmp_dir = fs::temp_directory_path() / "lyra_sort_module_test";
        fs::create_directories(tmp_dir);
        Path   test_slang = tmp_dir / "test_sort_import.slang";
        String src        = R"(
import lyra;
import Common.Sort;

[[lyra::binding(0, 0)]]
RWStructuredBuffer<uint> out_keys;

[shader("compute")]
[numthreads(1, 1, 1)]
void csmain(uint3 dt_id : SV_DispatchThreadID)
{
    uint k = float_to_sortable_uint(-1.5f);
    float f = sortable_uint_to_float(k);
    out_keys[dt_id.x] = float_to_sortable_uint_desc(f);
}
)";
        {
            std::ofstream out(test_slang);
            out << src;
        }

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

            StringView entries[] = {"csmain"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, nullptr, target, {.path = test_slang.string().c_str()}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
        }
        fs::remove_all(tmp_dir);
    }

    SUBCASE("RadixSortIndirect")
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

            StringView entries[] = {"cs_prepare_indirect_sort", "cs_histogram_indirect", "cs_scatter_indirect"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, &vfs, target, {.path = "sys://Shaders/Sort/RadixSortIndirect.slang"}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
            for (StringView entry : entries) {
                auto blob = compiled->find_blob(entry);
                REQUIRE(blob.has_value());
                CHECK(blob->size > 0);
            }
        }
    }

    SUBCASE("Common.GaussianSplat module")
    {
        Path tmp_dir = fs::temp_directory_path() / "lyra_gs_module_test";
        fs::create_directories(tmp_dir);
        Path   test_slang = tmp_dir / "test_gs_import.slang";
        String src        = R"(
import lyra;
import Common.GaussianSplat;

[[lyra::binding(0, 0)]]
StructuredBuffer<GPUGaussianSplat> splats;

[[lyra::binding(1, 0)]]
StructuredBuffer<float4> sh_rest;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<float4> out_proj;

[shader("compute")]
[numthreads(1, 1, 1)]
void csmain(uint3 dt_id : SV_DispatchThreadID)
{
    GPUGaussianSplat s    = splats[dt_id.x];
    float3x3         cov  = compute_covariance_3d(s.scale_opacity.xyz, s.rotation);
    float3x3         id3  = float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);
    ProjectedGaussian2D p = project_covariance_2d(float3(0.0, 0.0, -5.0), cov, id3, float2(500.0, 500.0), float2(0.5, 0.5));
    float3           rgb  = evaluate_gaussian_sh(dt_id.x, 3u, float3(0.0, 0.0, 1.0), s.sh0_flags.xyz, sh_rest);
    out_proj[dt_id.x]     = p.valid ? float4(rgb, p.radius) : float4(0.0);
}
)";
        {
            std::ofstream out(test_slang);
            out << src;
        }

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

            StringView entries[] = {"csmain"};
            auto       compiled  = ShaderCache::compile(&cache, *comp, nullptr, target, {.path = test_slang.string().c_str()}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
        }
        fs::remove_all(tmp_dir);
    }
}

TEST_CASE("rendering::gaussian_splat_layout" * doctest::description("Verify GPUGaussianSplat layout and SH stride helpers"))
{
    CHECK(sizeof(GPUGaussianSplat) == 64);
    CHECK(alignof(GPUGaussianSplat) >= 16);
    CHECK(get_gaussian_sh_rest_coeff_count(0) == 0);
    CHECK(get_gaussian_sh_rest_coeff_count(1) == 3);
    CHECK(get_gaussian_sh_rest_coeff_count(2) == 8);
    CHECK(get_gaussian_sh_rest_coeff_count(3) == 15);
    CHECK(get_gaussian_sh_rest_float4_stride(0) == 0);
    CHECK(get_gaussian_sh_rest_float4_stride(1) == 3);
    CHECK(get_gaussian_sh_rest_float4_stride(2) == 6);
    CHECK(get_gaussian_sh_rest_float4_stride(3) == 12);
}
