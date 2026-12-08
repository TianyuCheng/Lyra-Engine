#include <fstream>

#include <doctest/doctest.h>

#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/FileSystem/VFSAPI.h>

using namespace lyra;

TEST_CASE("rendering::gpu_sort_shaders_compile" * doctest::description("Compile and reflect Sort/*.slang and Common/Sort.slang"))
{
    FileLoader vfs(FSLoader::NATIVE);
    Path       assets_dir = Path(__FILE__).parent_path().parent_path().parent_path() / "Engine" / "Assets";
    REQUIRE(vfs.mount("sys://", assets_dir.c_str(), 0).has_value());

    ShaderCache cache(ShaderCacheDescriptor{
        .enabled = false,
    });

    CString inc_arr[] = {"sys://Shaders"};

    SUBCASE("PrefixSum")
    {
        for (CompileTarget target : {CompileTarget::SPIRV, CompileTarget::MSL}) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"cs_scan_local", "cs_scan_add"};
            auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/Sort/PrefixSum.slang", {}, entries);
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
        for (CompileTarget target : {CompileTarget::SPIRV, CompileTarget::MSL}) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"cs_bitonic_local", "cs_bitonic_global"};
            auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/Sort/BitonicSort.slang", {}, entries);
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
        for (CompileTarget target : {CompileTarget::SPIRV, CompileTarget::MSL}) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"cs_histogram", "cs_scatter"};
            auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/Sort/RadixSort.slang", {}, entries);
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

        for (CompileTarget target : {CompileTarget::SPIRV, CompileTarget::MSL}) {
            auto comp = Compiler::init(CompilerDescriptor{
                .flags     = CompileFlag::REFLECT,
                .target    = target,
                .includes  = inc_arr,
                .fs_loader = &vfs,
            });
            REQUIRE(comp.get() != nullptr);

            StringView entries[] = {"csmain"};
            auto       compiled  = cache.get_or_compile(*comp, nullptr, target, test_slang.string(), {}, entries);
            REQUIRE(compiled.has_value());
            CHECK(compiled->valid());
        }
        fs::remove_all(tmp_dir);
    }
}
