#include <doctest/doctest.h>
#include <cmath>
#include <algorithm>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/Passes/GPUDrivenRenderer.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Graphics/RHIUtils.h>

using namespace lyra;

namespace
{
    /**
     * @brief Evaluates whether a normal cone is culled from the camera position.
     * Matches cull_cluster_cone in Common/Culling.slang.
     */
    bool test_cone_cull(const Vector3& camera_pos, const Vector3& cone_apex, const Vector3& cone_axis, float cone_cutoff)
    {
        Vector3 to_camera = camera_pos - cone_apex;
        float   dist_sq   = glm::dot(to_camera, to_camera);
        if (dist_sq < 1e-4f) return false;
        Vector3 view_dir = to_camera * (1.0f / std::sqrt(dist_sq));
        return glm::dot(view_dir, cone_axis) <= cone_cutoff;
    }

    /**
     * @brief Simulated Two-Phase Occlusion Culling state machine.
     */
    struct MockCullingPipeline
    {
        enum State : uint
        {
            CANDIDATE_PHASE2 = 0,
            VISIBLE          = 1,
            CULLED_PERMANENT = 2,
        };

        struct Item
        {
            Vector3 center;
            float   radius;
            Vector3 cone_axis;
            float   cone_cutoff;
            float   depth;
        };

        Vector<Item> items;
        Vector<uint> visibility_history;
        Vector<uint> phase1_draws;
        Vector<uint> phase2_draws;

        void run_phase1(const Vector3& cam_pos, float prev_hiz_depth)
        {
            visibility_history.resize(items.size(), CULLED_PERMANENT);
            phase1_draws.clear();

            for (uint i = 0; i < static_cast<uint>(items.size()); ++i) {
                const auto& it = items[i];

                // 1. Frustum cull (simple Z range [-100..0])
                if (it.center.z > 0.0f || it.center.z < -100.0f) {
                    visibility_history[i] = CULLED_PERMANENT;
                    continue;
                }

                // 2. Normal cone backface cull
                if (glm::length(it.cone_axis) > 0.1f) {
                    if (test_cone_cull(cam_pos, it.center, it.cone_axis, it.cone_cutoff)) {
                        visibility_history[i] = CULLED_PERMANENT;
                        continue;
                    }
                }

                // 3. Hi-Z cull against previous frame
                if (it.depth > prev_hiz_depth) {
                    // Occluded in previous frame -> candidate for Phase 2
                    visibility_history[i] = CANDIDATE_PHASE2;
                } else {
                    // Visible in Phase 1
                    visibility_history[i] = VISIBLE;
                    phase1_draws.push_back(i);
                }
            }
        }

        void run_phase2(float current_hiz_depth)
        {
            phase2_draws.clear();

            for (uint i = 0; i < static_cast<uint>(items.size()); ++i) {
                // In Phase 2, only re-evaluate objects that were marked CANDIDATE_PHASE2
                if (visibility_history[i] != CANDIDATE_PHASE2) {
                    continue;
                }

                const auto& it = items[i];

                // Re-test against newly generated current frame Hi-Z depth
                if (it.depth <= current_hiz_depth) {
                    // Newly disoccluded!
                    visibility_history[i] = VISIBLE;
                    phase2_draws.push_back(i);
                } else {
                    visibility_history[i] = CULLED_PERMANENT;
                }
            }
        }
    };
} // namespace

TEST_CASE("rendering::gpudriven_cone_culling" * doctest::description("Meshlet normal cone backface culling mathematics"))
{
    Vector3 camera_pos{0.0f, 0.0f, 5.0f};

    // Cluster facing the camera (normal points towards +Z towards camera)
    Vector3 apex{0.0f, 0.0f, 0.0f};
    Vector3 axis_facing{0.0f, 0.0f, 1.0f};
    float   cutoff = 0.0f; // 90 degree half-angle

    CHECK_FALSE(test_cone_cull(camera_pos, apex, axis_facing, cutoff));

    // Cluster facing away from camera (normal points towards -Z away from camera)
    Vector3 axis_away{0.0f, 0.0f, -1.0f};
    CHECK(test_cone_cull(camera_pos, apex, axis_away, cutoff));

    // Cluster at glancing angle
    Vector3 axis_glance{1.0f, 0.0f, 0.0f};
    CHECK(test_cone_cull(camera_pos, apex, axis_glance, cutoff));
}

TEST_CASE("rendering::gpudriven_two_phase_culling_logic" * doctest::description("Two-Phase GPU-Driven occlusion culling state machine"))
{
    MockCullingPipeline pipeline;
    Vector3             cam_pos{0.0f, 0.0f, 0.0f};

    // Item 0: Front visible object (depth = 10)
    pipeline.items.push_back({{0.0f, 0.0f, -10.0f}, 1.0f, {0.0f, 0.0f, 1.0f}, 0.0f, 10.0f});
    // Item 1: Previously occluded object, now disoccluded (depth = 30)
    pipeline.items.push_back({{2.0f, 0.0f, -30.0f}, 1.0f, {0.0f, 0.0f, 1.0f}, 0.0f, 30.0f});
    // Item 2: Permanently occluded object (depth = 80)
    pipeline.items.push_back({{0.0f, 0.0f, -80.0f}, 1.0f, {0.0f, 0.0f, 1.0f}, 0.0f, 80.0f});
    // Item 3: Back-facing normal cone object (culled permanently by cone test)
    pipeline.items.push_back({{0.0f, 0.0f, -15.0f}, 1.0f, {0.0f, 0.0f, -1.0f}, 0.0f, 15.0f});
    // Item 4: Object behind camera (culled permanently by frustum test)
    pipeline.items.push_back({{0.0f, 0.0f, 10.0f}, 1.0f, {0.0f, 0.0f, -1.0f}, 0.0f, 10.0f});

    // Phase 1: In previous frame, occluder was at depth 20.
    // Item 0 (depth 10) is visible.
    // Item 1 (depth 30) is occluded by prev occluder (20) -> CANDIDATE_PHASE2.
    // Item 2 (depth 80) is occluded by prev occluder (20) -> CANDIDATE_PHASE2.
    // Item 3 (cone facing away) -> CULLED_PERMANENT.
    // Item 4 (behind camera) -> CULLED_PERMANENT.
    pipeline.run_phase1(cam_pos, 20.0f);

    CHECK_EQ(pipeline.phase1_draws.size(), 1);
    CHECK_EQ(pipeline.phase1_draws[0], 0);

    CHECK_EQ(pipeline.visibility_history[0], MockCullingPipeline::VISIBLE);
    CHECK_EQ(pipeline.visibility_history[1], MockCullingPipeline::CANDIDATE_PHASE2);
    CHECK_EQ(pipeline.visibility_history[2], MockCullingPipeline::CANDIDATE_PHASE2);
    CHECK_EQ(pipeline.visibility_history[3], MockCullingPipeline::CULLED_PERMANENT);
    CHECK_EQ(pipeline.visibility_history[4], MockCullingPipeline::CULLED_PERMANENT);

    // Phase 2: Occluder moved away! Current frame Hi-Z depth at Item 1 footprint is now 50.0.
    // Item 1 (depth 30 <= 50) is now DISOCCLUDED and added to Phase 2 draws!
    // Item 2 (depth 80 > 50) remains occluded.
    pipeline.run_phase2(50.0f);

    CHECK_EQ(pipeline.phase2_draws.size(), 1);
    CHECK_EQ(pipeline.phase2_draws[0], 1); // Item 1 correctly disoccluded!

    CHECK_EQ(pipeline.visibility_history[0], MockCullingPipeline::VISIBLE);
    CHECK_EQ(pipeline.visibility_history[1], MockCullingPipeline::VISIBLE);
    CHECK_EQ(pipeline.visibility_history[2], MockCullingPipeline::CULLED_PERMANENT);
}

TEST_CASE("rendering::rhi_mesh_shader_commands" * doctest::description("RHI task and mesh shader dispatch commands"))
{
    // Verify RHI features and command dispatch on active RHI
    auto& device = RHI::get_current_device();
    if (device.valid()) {
        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "mesh_task_test_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);

        // Verify wgpu-aligned mesh pipeline types (GPUTaskState & GPUMeshState inherit from GPUProgrammableStage)
        GPUTaskState task{};
        CHECK_EQ(StringView(task.entry_point), "main");
        GPUMeshState mesh{};
        CHECK_EQ(StringView(mesh.entry_point), "main");

        GPUMeshPipelineDescriptor mesh_pdesc{};
        mesh_pdesc.task = task;
        mesh_pdesc.mesh = mesh;
        CHECK_EQ(mesh_pdesc.primitive.topology, GPUPrimitiveTopology::TRIANGLE_LIST);

        // Command encoder methods exist and can be called safely
        cmdbuf.draw_mesh_tasks(4, 1, 1);

        auto bdesc                 = GPUBufferDescriptor{};
        bdesc.size                 = sizeof(GPUDrawMeshTasksIndirectCommand);
        bdesc.usage                = GPUBufferUsage::INDIRECT | GPUBufferUsage::MAP_WRITE;
        bdesc.mapped_at_creation   = true;
        auto ind_buf               = device.create_buffer(bdesc);
        auto mapped                = ind_buf.get_mapped_range<GPUDrawMeshTasksIndirectCommand>();
        mapped.data->group_count_x = 8;
        mapped.data->group_count_y = 1;
        mapped.data->group_count_z = 1;
        ind_buf.unmap();

        cmdbuf.draw_mesh_tasks_indirect(ind_buf, 0);
        cmdbuf.submit();
        device.wait();

        ind_buf.destroy();
    }
}

TEST_CASE("rendering::gpudriven_renderer_two_phase_execution" * doctest::description("Forward GPUDriven strategy and GPUDrivenRenderer two-phase execution and telemetry"))
{
    RendererPlugin plugin;
    REQUIRE(plugin.load("lyra-forward"));

    auto api = plugin.get_api();
    REQUIRE(api != nullptr);

    auto caps = api->get_capabilities();
    CHECK(caps.features.contains(RendererCapabilityFlag::COMPUTE_CULLING));
    CHECK(caps.features.contains(RendererCapabilityFlag::MESH_SHADERS));
    CHECK(caps.supported_primitives.contains(PrimitiveSupport::MESHLET));

    RendererHandle     handle{};
    RendererDescriptor desc{};
    CHECK(api->create_renderer(handle, desc));
    CHECK(handle.valid());

    // Configure Forward with GPU-driven execution strategy + two-phase culling via TOML
    CHECK(api->configure(handle, toml::parse("use_gpu_driven = true\nenable_two_phase_cull = true\nenable_hiz_culling = true\n")));
    api->delete_renderer(handle);

    // Exercise GPUDrivenRenderer directly for unit-level telemetry without an active RHI
    GPUDrivenRenderer renderer;
    CHECK(renderer.configure(toml::parse("enable_two_phase_cull = true\nenable_hiz_culling = true\n")));

    FrameGraphBuilder builder;
    RenderView        view{};
    RenderScene       scene{};

    // Add sample meshes
    for (uint i = 0; i < 8; ++i) {
        MeshPrimitive prim{};
        prim.index_count  = 36;
        prim.first_index  = 0;
        prim.world_bounds = Bounds3D({-1.0f, -1.0f, -10.0f}, {1.0f, 1.0f, -8.0f});
        scene.meshes.push_back(prim);
    }

    RenderFrameContext ctx{
        .builder        = builder,
        .view           = view,
        .scene          = scene,
        .color_target   = {},
        .depth_target   = {},
        .color_format   = GPUTextureFormat::RGBA8UNORM,
        .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
        .render_extent  = {1280, 720},
        .display_extent = {1280, 720},
    };

    auto out_target = renderer.render(ctx);
    (void)out_target;

    RendererStats stats{};
    renderer.get_statistics(stats);
    CHECK_EQ(stats.primitives_count, 8 * 12); // 8 meshes * 12 triangles = 96
}
