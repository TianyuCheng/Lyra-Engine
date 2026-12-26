#include <doctest/doctest.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>

using namespace lyra;

TEST_CASE("rendering::shadow_buffers_layout")
{
    CHECK_EQ(sizeof(GPULightData), 80u);
    CHECK_EQ(sizeof(GPUSpotShadowData), 80u);
}

TEST_CASE("rendering::scene_lighting_shadow_indices")
{
    RenderScene scene{};

    RenderLight dir{};
    dir.type         = RenderLightType::DIRECTIONAL;
    dir.cast_shadows = true;
    scene.directional_lights.push_back(dir);

    RenderLight spot0{};
    spot0.type             = RenderLightType::SPOT;
    spot0.position         = Vector3(0.0f, 5.0f, 0.0f);
    spot0.direction        = Vector3(0.0f, -1.0f, 0.0f);
    spot0.range            = 15.0f;
    spot0.spot_outer_angle = 0.6f;
    spot0.cast_shadows     = true;
    scene.local_lights.push_back(spot0);

    RenderLight spot_no_shadow  = spot0;
    spot_no_shadow.cast_shadows = false;
    scene.local_lights.push_back(spot_no_shadow);

    RenderLight point0{};
    point0.type         = RenderLightType::POINT;
    point0.position     = Vector3(2.0f, 3.0f, 1.0f);
    point0.range        = 12.0f;
    point0.cast_shadows = true;
    scene.local_lights.push_back(point0);

    RenderLight point_invalid_range = point0;
    point_invalid_range.range       = 0.0f;
    scene.local_lights.push_back(point_invalid_range);

    RenderLight spot1 = spot0;
    scene.local_lights.push_back(spot1);

    // Verify ShadowMapPass::add builds expected frame graph resources & counts
    FrameGraphBuilder builder;
    RenderView        view{};
    ShadowMapPass     shadow_pass;

    auto s_data = shadow_pass.add(builder, view, scene);
    CHECK(s_data.shadow_map_array.valid());
    CHECK(s_data.spot_shadow_maps.valid());
    CHECK(s_data.point_shadow_cubes.valid());
    CHECK_EQ(s_data.spot_shadow_count, 2u);
    CHECK_EQ(s_data.point_shadow_count, 1u);
}

TEST_CASE("rendering::shadow_map_pass_no_local_shadows")
{
    RenderScene scene{};

    RenderLight point0{};
    point0.type         = RenderLightType::POINT;
    point0.range        = 10.0f;
    point0.cast_shadows = false;
    scene.local_lights.push_back(point0);

    FrameGraphBuilder builder;
    RenderView        view{};
    ShadowMapPass     shadow_pass;

    auto s_data = shadow_pass.add(builder, view, scene);
    CHECK(s_data.shadow_map_array.valid());
    CHECK_FALSE(s_data.spot_shadow_maps.valid());
    CHECK_FALSE(s_data.point_shadow_cubes.valid());
    CHECK_EQ(s_data.spot_shadow_count, 0u);
    CHECK_EQ(s_data.point_shadow_count, 0u);
}
