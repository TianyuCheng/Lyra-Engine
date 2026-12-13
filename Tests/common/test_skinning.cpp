#include <doctest/doctest.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Scene/AnimationSystem.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>

using namespace lyra;

TEST_CASE("rendering::skeleton_and_animation" * doctest::description("Skeleton hierarchy and animation clip evaluation"))
{
    SkeletonAsset skel;

    Bone root{};
    root.name                = "root";
    root.parent              = -1;
    root.bind_translation    = Vector3(0.0f, 1.0f, 0.0f);
    root.inverse_bind_matrix = glm::translate(Matrix4x4(1.0f), Vector3(0.0f, -1.0f, 0.0f));
    skel.bones.push_back(root);

    Bone child{};
    child.name                = "child";
    child.parent              = 0;
    child.bind_translation    = Vector3(2.0f, 0.0f, 0.0f);
    child.inverse_bind_matrix = glm::translate(Matrix4x4(1.0f), Vector3(-2.0f, -1.0f, 0.0f));
    skel.bones.push_back(child);

    SUBCASE("find_bone")
    {
        CHECK(skel.find_bone("root") == 0);
        CHECK(skel.find_bone("child") == 1);
        CHECK(skel.find_bone("missing") == -1);
    }

    SUBCASE("bind pose produces identity skinning matrices")
    {
        Vector<Matrix4x4> matrices(skel.bones.size(), Matrix4x4(0.0f));
        evaluate_bind_pose(skel, Span<Matrix4x4>(matrices));

        for (const auto& m : matrices) {
            for (int c = 0; c < 4; ++c) {
                for (int r = 0; r < 4; ++r) {
                    float expected = (c == r) ? 1.0f : 0.0f;
                    CHECK(m[c][r] == doctest::Approx(expected).epsilon(1e-4f));
                }
            }
        }
    }

    SUBCASE("linear and step animation evaluation")
    {
        AnimationClipAsset clip;
        clip.clip_name = "move";
        clip.duration  = 2.0f;

        AnimationChannel root_ch;
        root_ch.target_bone               = "root";
        root_ch.translation.interpolation = AnimationInterpolation::LINEAR;
        root_ch.translation.times         = {0.0f, 2.0f};
        root_ch.translation.values        = {Vector3(0.0f, 1.0f, 0.0f), Vector3(0.0f, 5.0f, 0.0f)};
        clip.channels.push_back(root_ch);

        AnimationChannel child_ch;
        child_ch.target_bone         = "child";
        child_ch.scale.interpolation = AnimationInterpolation::STEP;
        child_ch.scale.times         = {0.0f, 1.0f};
        child_ch.scale.values        = {Vector3(1.0f), Vector3(2.0f)};
        clip.channels.push_back(child_ch);

        Vector<Matrix4x4> matrices(skel.bones.size(), Matrix4x4(1.0f));
        evaluate_animation_clip(skel, clip, 1.0f, Span<Matrix4x4>(matrices));

        // at t=1.0, root moves from y=1 to y=3 (delta +2 in y)
        Vector4 root_p = matrices[0] * Vector4(0.0f, 1.0f, 0.0f, 1.0f);
        CHECK(root_p.x == doctest::Approx(0.0f).epsilon(1e-4f));
        CHECK(root_p.y == doctest::Approx(3.0f).epsilon(1e-4f));
        CHECK(root_p.z == doctest::Approx(0.0f).epsilon(1e-4f));

        // child inherits root translation (+2 in y) and scales by 2 at t=1.0
        Vector4 child_p = matrices[1] * Vector4(2.0f, 1.0f, 0.0f, 1.0f);
        CHECK(child_p.y == doctest::Approx(3.0f).epsilon(1e-4f));
    }
}

TEST_CASE("rendering::skinning_shader_compile" * doctest::description("Compile and reflect SkinningPass.slang"))
{
    FileLoader vfs(FSLoader::NATIVE);
    Path       assets_dir = Path(__FILE__).parent_path().parent_path().parent_path() / "Engine" / "Assets";
    REQUIRE(vfs.mount("sys://", assets_dir.c_str(), 0).has_value());

    ShaderCache cache(ShaderCacheDescriptor{
        .enabled = false,
    });

    CString inc_arr[] = {"sys://Shaders"};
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

        StringView entries[] = {"csmain_lbs", "csmain_dqs"};
        auto       compiled  = cache.get_or_compile(*comp, &vfs, target, "sys://Shaders/Skinning/SkinningPass.slang", {}, entries);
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
