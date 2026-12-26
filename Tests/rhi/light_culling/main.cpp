#include "helper.h"

#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Transform.h>

#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

struct GPUClusterRecord
{
    uint offset = 0;
    uint count  = 0;
};

struct CullingReadback
{
    LightCullingStats        stats{};
    Vector<GPUClusterRecord> grid;
    Vector<uint>             indices;
    FroxelGridDesc           froxel{};
    uint                     index_capacity = 0;
};

static RenderView make_test_view(uint width, uint height, float near_p = 0.1f, float far_p = 100.0f)
{
    RenderView view{};
    view.render_extent       = {width, height};
    view.near_plane          = near_p;
    view.far_plane           = far_p;
    view.fov                 = 60.0f;
    view.camera_position     = Vector3(0.0f, 0.0f, 5.0f);
    view.view                = glm::lookAt(view.camera_position, Vector3(0.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f));
    view.projection          = glm::perspective(glm::radians(view.fov), static_cast<float>(width) / static_cast<float>(height), near_p, far_p);
    view.view_projection     = view.projection * view.view;
    view.inv_view            = glm::inverse(view.view);
    view.inv_projection      = glm::inverse(view.projection);
    view.inv_view_projection = glm::inverse(view.view_projection);
    return view;
}

static RenderScene make_overlapping_lights_scene(uint local_light_count, bool reverse_order, bool include_directional = true)
{
    RenderScene scene{};

    if (include_directional) {
        RenderLight sun{};
        sun.type      = RenderLightType::DIRECTIONAL;
        sun.direction = glm::normalize(Vector3(0.2f, -1.0f, -0.3f));
        sun.color     = Vector3(1.0f);
        sun.intensity = 10000.0f;
        scene.directional_lights.push_back(sun);
    }

    scene.local_lights.reserve(local_light_count);
    for (uint i = 0; i < local_light_count; ++i) {
        const uint  id = reverse_order ? (local_light_count - 1u - i) : i;
        RenderLight light{};
        light.type = RenderLightType::POINT;
        // All lights overlap the frustum center with unique slight X offsets so each light is uniquely identifiable
        light.position  = Vector3(static_cast<float>(id) * 0.001f, 0.0f, 0.0f);
        light.range     = 20.0f;
        light.color     = Vector3(1.0f, static_cast<float>(id + 1u) / static_cast<float>(local_light_count + 1u), 0.25f);
        light.intensity = 1.0f;
        scene.local_lights.push_back(light);
    }

    return scene;
}

static uint align_up_256(uint value)
{
    return (value + 255u) & ~255u;
}

static float half_to_float(ushort h)
{
    const uint sign = (static_cast<uint>(h) & 0x8000u) << 16u;
    const uint exp  = (h >> 10u) & 0x1Fu;
    const uint mant = h & 0x03FFu;
    uint       bits = 0u;
    if (exp == 0u) {
        if (mant == 0u) {
            bits = sign;
        } else {
            uint e = 127u - 14u;
            uint m = mant;
            while ((m & 0x0400u) == 0u) {
                m <<= 1u;
                e--;
            }
            m &= 0x03FFu;
            bits = sign | (e << 23u) | (m << 13u);
        }
    } else if (exp == 31u) {
        bits = sign | 0x7F800000u | (mant << 13u);
    } else {
        bits = sign | ((exp + (127u - 15u)) << 23u) | (mant << 13u);
    }
    float out = 0.0f;
    std::memcpy(&out, &bits, sizeof(float));
    return out;
}

static uint expected_center_cluster(const FroxelGridDesc& froxel, const RenderView& view, const Vector3& world_pos)
{
    const Vector4 view_pos = view.view * Vector4(world_pos, 1.0f);
    const Vector4 clip_pos = view.projection * view_pos;
    const Vector3 ndc      = Vector3(clip_pos) / clip_pos.w;
    const float   screen_x = (ndc.x * 0.5f + 0.5f) * froxel.screen_resolution.x;
    const float   screen_y = (0.5f - ndc.y * 0.5f) * froxel.screen_resolution.y;
    return froxel.compute_froxel_index(screen_x, screen_y, std::abs(view_pos.z));
}

struct LightCullingTestApp : public TestApp
{
    LightCullingPass            light_culling_pass;
    ForwardPass                 forward_pass;
    TonemappingPass             tonemap_pass;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    ResourceRetire              retire;
    Own<GeometryCache>          geo_cache;
    Own<RenderWorld>            render_world;
    FrameGraph::Allocator       fg_allocator{&resource_retire};
    FrameArena                  arena;

    explicit LightCullingTestApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();
        arena.init(device);
        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
        auto sys_res              = get_system_resources();
        auto init_ctx             = make_init_context(&sys_res);
        REQUIRE(light_culling_pass.init(init_ctx));
        REQUIRE(forward_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = GPUTextureFormat::DEPTH32FLOAT, .cache = geometry_bind_group_cache}));
        REQUIRE(tonemap_pass.init(init_ctx, {.output_format = get_backbuffer_format()}));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);
        render_world = make_own<RenderWorld>(*geo_cache);

        verify_all();
    }

    ~LightCullingTestApp() override
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();
        device.wait();
        tonemap_pass.destroy();
        forward_pass.destroy();
        light_culling_pass.destroy();
        arena.destroy();
        if (geometry_bind_group_cache) {
            geometry_bind_group_cache->destroy();
            geometry_bind_group_cache.reset();
        }
    }

    CullingReadback run_culling(const RenderView& view, const RenderScene& scene, const LightCullingConfig& config)
    {
        auto& device = RHI::get_current_device();
        RHI::new_frame();
        resource_retire.tick();
        arena.tick();

        SceneLighting scene_lighting{};
        scene_lighting.init(scene, arena, device);

        FrameGraphBuilder builder{};
        auto              culling_data = light_culling_pass.add(builder, view, scene, scene_lighting.lights_slice, config);

        const uint      total_clusters = culling_data.froxel.total_froxels();
        const GPUSize64 grid_bytes     = static_cast<GPUSize64>(total_clusters) * sizeof(GPUClusterRecord);
        const GPUSize64 index_bytes    = static_cast<GPUSize64>(culling_data.index_list_capacity) * sizeof(uint);
        const GPUSize64 stats_bytes    = sizeof(LightCullingStats);

        auto create_readback = [&](GPUSize64 bytes, CString label) -> GPUBuffer {
            GPUBufferDescriptor rdesc{};
            rdesc.label = label;
            rdesc.size  = std::max<GPUSize64>(bytes, 16);
            rdesc.usage = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;
            return device.create_buffer(rdesc);
        };

        GPUBuffer stats_staging = create_readback(stats_bytes, "light_culling_stats_readback");
        GPUBuffer grid_staging  = create_readback(grid_bytes, "light_culling_grid_readback");
        GPUBuffer index_staging = create_readback(index_bytes, "light_culling_index_readback");

        builder.add_pass(
            "LightCullingReadbackPass",
            [&](FrameGraphPassBuilder& pass_builder) {
                (void)pass_builder.read(culling_data.stats_buffer);
                (void)pass_builder.read(culling_data.cluster_grid_buffer);
                (void)pass_builder.read(culling_data.light_index_list);
                pass_builder.preserve();
            },
            [&](FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
                auto s_buf = resources.get<FrameGraphBuffer>(culling_data.stats_buffer);
                auto g_buf = resources.get<FrameGraphBuffer>(culling_data.cluster_grid_buffer);
                auto i_buf = resources.get<FrameGraphBuffer>(culling_data.light_index_list);
                REQUIRE(s_buf != nullptr);
                REQUIRE(g_buf != nullptr);
                REQUIRE(i_buf != nullptr);

                auto copy_fg_buf = [&](GPUBufferHandle src_h, const GPUBuffer& dst_buf, GPUSize64 bytes) {
                    GPUBuffer src_buf{};
                    src_buf.handle = src_h;
                    fg_ctx->cmdlist.resource_barrier(state_transition(
                        src_buf,
                        unordered_access_buffer_state(GPUBarrierSync::ALL),
                        copy_src_buffer_state(),
                        0,
                        bytes));
                    fg_ctx->cmdlist.copy_buffer_to_buffer(src_buf, 0, dst_buf, 0, bytes);
                    fg_ctx->cmdlist.resource_barrier(state_transition(
                        src_buf,
                        copy_src_buffer_state(),
                        unordered_access_buffer_state(GPUBarrierSync::ALL),
                        0,
                        bytes));
                };

                copy_fg_buf(s_buf->buffer, stats_staging, stats_bytes);
                copy_fg_buf(g_buf->buffer, grid_staging, grid_bytes);
                copy_fg_buf(i_buf->buffer, index_staging, index_bytes);
            });

        auto         command = device.create_command_buffer({});
        ViewUniforms view_uniforms{};
        view_uniforms.init(view, arena);
        auto graph  = builder.build();
        auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms, &scene_lighting};
        graph->execute(&fg_ctx, &fg_allocator);
        command.submit();
        RHI::end_frame();
        device.wait();
        resource_retire.drain();

        CullingReadback result{};
        result.froxel         = culling_data.froxel;
        result.index_capacity = culling_data.index_list_capacity;
        result.grid.resize(total_clusters);
        result.indices.resize(culling_data.index_list_capacity);

        stats_staging.map(GPUMapMode::READ, 0, stats_bytes);
        std::memcpy(&result.stats, stats_staging.get_mapped_range().data, stats_bytes);
        stats_staging.unmap();

        grid_staging.map(GPUMapMode::READ, 0, grid_bytes);
        std::memcpy(result.grid.data(), grid_staging.get_mapped_range().data, grid_bytes);
        grid_staging.unmap();

        index_staging.map(GPUMapMode::READ, 0, index_bytes);
        std::memcpy(result.indices.data(), index_staging.get_mapped_range().data, index_bytes);
        index_staging.unmap();

        stats_staging.destroy();
        grid_staging.destroy();
        index_staging.destroy();

        return result;
    }

    Vector<uint> extract_sorted_light_ids(const CullingReadback& rb, uint cluster_idx, uint total_local_lights, bool reversed)
    {
        const auto&  rec = rb.grid.at(cluster_idx);
        Vector<uint> ids;
        ids.reserve(rec.count);
        for (uint i = 0; i < rec.count; ++i) {
            const uint raw_idx = rb.indices.at(rec.offset + i);
            // Index 0 is the directional light in SceneLighting, local lights start at index 1
            REQUIRE(raw_idx >= 1u);
            const uint local_pos = raw_idx - 1u;
            REQUIRE(local_pos < total_local_lights);
            const uint logical_id = reversed ? (total_local_lights - 1u - local_pos) : local_pos;
            ids.push_back(logical_id);
        }
        std::sort(ids.begin(), ids.end());
        return ids;
    }

    void verify_65_overlapping_lights_fixed_and_compact()
    {
        const uint       width      = 320;
        const uint       height     = 180;
        const uint       num_locals = 65;
        const RenderView view       = make_test_view(width, height, 0.1f, 100.0f);

        const RenderScene scene_fwd = make_overlapping_lights_scene(num_locals, false, true);
        const RenderScene scene_rev = make_overlapping_lights_scene(num_locals, true, true);

        // 1. FIXED mode (64 per-cluster cap): overflow is explicitly reported, directional light excluded, order affects dropped light
        LightCullingConfig fixed_cfg{};
        fixed_cfg.allocation_mode        = LightCullingAllocationMode::FIXED;
        fixed_cfg.max_lights_per_cluster = 64u;

        const auto fixed_fwd = run_culling(view, scene_fwd, fixed_cfg);
        const auto fixed_rev = run_culling(view, scene_rev, fixed_cfg);

        CHECK(fixed_fwd.stats.has_overflow());
        CHECK(fixed_fwd.stats.overflow_clusters > 0u);
        CHECK(fixed_fwd.stats.dropped_light_refs > 0u);
        CHECK_EQ(fixed_fwd.stats.max_lights_per_cluster, num_locals); // 65, NOT 66 (directional skipped) and NOT 64 (true count tracked)
        CHECK_EQ(fixed_fwd.stats.total_light_refs, fixed_fwd.stats.written_light_refs + fixed_fwd.stats.dropped_light_refs);

        CHECK_EQ(fixed_rev.stats.overflow_clusters, fixed_fwd.stats.overflow_clusters);
        CHECK_EQ(fixed_rev.stats.dropped_light_refs, fixed_fwd.stats.dropped_light_refs);
        CHECK_EQ(fixed_rev.stats.max_lights_per_cluster, num_locals);

        const uint center_idx = expected_center_cluster(fixed_fwd.froxel, view, Vector3(0.0f, 0.0f, 0.0f));
        CHECK_EQ(fixed_fwd.grid.at(center_idx).count, 64u);
        CHECK_EQ(fixed_rev.grid.at(center_idx).count, 64u);

        const auto fixed_fwd_ids = extract_sorted_light_ids(fixed_fwd, center_idx, num_locals, false);
        const auto fixed_rev_ids = extract_sorted_light_ids(fixed_rev, center_idx, num_locals, true);
        // Forward drops logical ID 64; reverse drops logical ID 0
        CHECK(std::find(fixed_fwd_ids.begin(), fixed_fwd_ids.end(), 64u) == fixed_fwd_ids.end());
        CHECK(std::find(fixed_rev_ids.begin(), fixed_rev_ids.end(), 0u) == fixed_rev_ids.end());
        CHECK_NE(fixed_fwd_ids, fixed_rev_ids);

        // 2. COMPACT mode (default): zero overflow, all 65 lights preserved, 100% order-independent
        LightCullingConfig compact_cfg{};
        compact_cfg.allocation_mode = LightCullingAllocationMode::COMPACT;

        const auto compact_fwd = run_culling(view, scene_fwd, compact_cfg);
        const auto compact_rev = run_culling(view, scene_rev, compact_cfg);

        CHECK_FALSE(compact_fwd.stats.has_overflow());
        CHECK_EQ(compact_fwd.stats.overflow_clusters, 0u);
        CHECK_EQ(compact_fwd.stats.dropped_light_refs, 0u);
        CHECK_EQ(compact_fwd.stats.max_lights_per_cluster, num_locals);
        CHECK_EQ(compact_fwd.stats.written_light_refs, compact_fwd.stats.total_light_refs);
        CHECK_EQ(compact_fwd.stats.total_light_refs, fixed_fwd.stats.total_light_refs);

        CHECK_FALSE(compact_rev.stats.has_overflow());
        CHECK_EQ(compact_rev.stats.total_light_refs, compact_fwd.stats.total_light_refs);
        CHECK_EQ(compact_rev.grid.at(center_idx).count, num_locals);
        CHECK_EQ(compact_fwd.grid.at(center_idx).count, num_locals);

        const auto compact_fwd_ids = extract_sorted_light_ids(compact_fwd, center_idx, num_locals, false);
        const auto compact_rev_ids = extract_sorted_light_ids(compact_rev, center_idx, num_locals, true);
        CHECK_EQ(compact_fwd_ids, compact_rev_ids);
        CHECK_EQ(compact_fwd_ids.size(), num_locals);

        // 3. COMPACT global capacity overflow telemetry when intentionally constrained
        LightCullingConfig tight_cfg{};
        tight_cfg.allocation_mode         = LightCullingAllocationMode::COMPACT;
        tight_cfg.explicit_index_capacity = 64u;

        const auto tight_rb = run_culling(view, scene_fwd, tight_cfg);
        CHECK(tight_rb.stats.has_overflow());
        CHECK_EQ(tight_rb.stats.capacity_indices, 64u);
        CHECK_LE(tight_rb.stats.written_light_refs, 64u);
        CHECK_EQ(tight_rb.stats.dropped_light_refs, tight_rb.stats.total_light_refs - tight_rb.stats.written_light_refs);
        for (const auto& rec : tight_rb.grid) {
            CHECK_LE(rec.offset + rec.count, 64u);
        }
    }

    void verify_custom_tile_size_and_linear_depth_end_to_end()
    {
        const uint       width  = 256;
        const uint       height = 192;
        const RenderView view   = make_test_view(width, height, 0.1f, 100.0f);

        // Non-default 32x32 tiles + 16 LINEAR depth slices
        LightCullingConfig cfg{};
        cfg.froxel.tile_size_x        = 32u;
        cfg.froxel.tile_size_y        = 32u;
        cfg.froxel.depth_slices       = 16u;
        cfg.froxel.depth_distribution = FroxelDepthDistribution::LINEAR;
        cfg.allocation_mode           = LightCullingAllocationMode::COMPACT;

        // Place a small-radius point light at an off-center position at view-space Z = -20.0 (world Z = -15.0)
        // Tests both non-default 32x32 XY tiles and LINEAR slice ~3 vs EXPONENTIAL slice ~12 (completely disjoint)
        const Vector3 light_pos(4.0f, 3.0f, -15.0f);

        RenderScene scene{};
        RenderLight pt{};
        pt.type         = RenderLightType::POINT;
        pt.position     = light_pos;
        pt.range        = 2.0f;
        pt.color        = Vector3(1.0f, 0.05f, 0.0f);
        pt.intensity    = 500.0f;
        pt.cast_shadows = false;
        scene.local_lights.push_back(pt);

        const auto rb = run_culling(view, scene, cfg);
        CHECK_EQ(rb.froxel.grid_x, 8u); // 256 / 32
        CHECK_EQ(rb.froxel.grid_y, 6u); // 192 / 32
        CHECK_EQ(rb.froxel.grid_z, 16u);
        CHECK_EQ(rb.froxel.tile_size_x, 32u);
        CHECK_EQ(rb.froxel.tile_size_y, 32u);
        CHECK_EQ(rb.froxel.depth_distribution, FroxelDepthDistribution::LINEAR);
        CHECK_FALSE(rb.stats.has_overflow());
        CHECK(rb.stats.non_empty_clusters > 0u);

        const uint linear_idx = expected_center_cluster(rb.froxel, view, light_pos);
        CHECK_EQ(rb.grid.at(linear_idx).count, 1u);

        // Verify the exponential slice for the same world position does NOT falsely contain the light
        FroxelGridConfig exp_cfg   = cfg.froxel;
        exp_cfg.depth_distribution = FroxelDepthDistribution::EXPONENTIAL;
        const auto exp_desc        = FroxelGridDesc::from_view(view, exp_cfg);
        const uint exp_idx         = expected_center_cluster(exp_desc, view, light_pos);
        CHECK_NE(exp_idx, linear_idx);
        CHECK_EQ(rb.grid.at(exp_idx).count, 0u);

        // End-to-end consumer verification: render a cube right behind the light via ForwardPass using params.froxel
        // Cube of scale 2.0 centered at light_pos + (0, 0, -1.5) puts its front (+Z) face at light_pos + (0, 0, -0.5)
        World ecs_world;
        auto  quad_entity           = ecs_world.create("TargetCube");
        auto& quad_mesh             = ecs_world.add_component<Mesh>(quad_entity);
        quad_mesh.mesh              = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
        quad_mesh.material          = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
        auto& quad_xform            = ecs_world.add_component<TransformLocal>(quad_entity);
        quad_xform.position         = light_pos + Vector3(0.0f, 0.0f, -1.5f);
        quad_xform.rotation         = Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
        quad_xform.scale            = Vector3(2.0f);
        const Matrix4x4 world_xform = glm::translate(Matrix4x4(1.0f), quad_xform.position) *
                                      glm::scale(Matrix4x4(1.0f), quad_xform.scale);
        ecs_world.add_component<TransformWorld>(quad_entity, TransformWorld{.xform = world_xform});

        auto& device = RHI::get_current_device();
        RHI::new_frame();
        resource_retire.tick();
        arena.tick();

        RendererCapabilities caps{};
        caps.features               = RendererCapabilityFlag::RASTERIZATION;
        caps.supported_primitives   = PrimitiveSupport::MESH;
        caps.max_directional_lights = 4;
        caps.max_local_lights       = 4096;
        caps.max_samples_per_pixel  = 1;
        caps.supports_hdr           = true;
        render_world->extract(ecs_world, caps);
        RenderScene forward_scene = render_world->get_scene();
        forward_scene.local_lights.push_back(pt);
        forward_scene.ambient_intensity = 0.0f;
        forward_scene.ambient_color     = Vector3(0.0f);

        SceneLighting scene_lighting{};
        scene_lighting.init(forward_scene, arena, device);

        // Project surface point directly behind the light to pixel coordinates
        const Vector3 surface_pos = light_pos + Vector3(0.0f, 0.0f, -0.5f);
        const Vector4 clip        = view.view_projection * Vector4(surface_pos, 1.0f);
        const Vector3 ndc         = Vector3(clip) / clip.w;
        const uint    px          = static_cast<uint>(std::clamp((ndc.x * 0.5f + 0.5f) * static_cast<float>(width), 0.0f, static_cast<float>(width - 1u)));
        const uint    py          = static_cast<uint>(std::clamp((0.5f - ndc.y * 0.5f) * static_cast<float>(height), 0.0f, static_cast<float>(height - 1u)));

        FrameGraphBuilder builder{};
        auto              culling_data = light_culling_pass.add(builder, view, forward_scene, scene_lighting.lights_slice, cfg);

        struct TargetsData
        {
            FrameGraphHandle<FrameGraphTexture> color;
            FrameGraphHandle<FrameGraphTexture> depth;
        };
        auto targets = builder.add_pass<TargetsData>(
            "AllocTargets",
            [&](TargetsData& data, FrameGraphPassBuilder& pb) {
                GPUTextureDescriptor cdesc{};
                cdesc.label  = "lc_test_hdr";
                cdesc.size   = {width, height, 1};
                cdesc.format = GPUTextureFormat::RGBA16FLOAT;
                cdesc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::COPY_SRC;
                data.color   = pb.create<FrameGraphTexture>(cdesc);

                GPUTextureDescriptor ddesc{};
                ddesc.label  = "lc_test_depth";
                ddesc.size   = {width, height, 1};
                ddesc.format = GPUTextureFormat::DEPTH32FLOAT;
                ddesc.usage  = GPUTextureUsage::RENDER_ATTACHMENT;
                data.depth   = pb.create<FrameGraphTexture>(ddesc);
            },
            [](const TargetsData&, FrameGraphResources&, FrameGraphContext*) {
            });

        ForwardPassParams fp_params{
            .color_target        = targets.color,
            .depth_target        = targets.depth,
            .cluster_grid_buffer = culling_data.cluster_grid_buffer,
            .light_index_list    = culling_data.light_index_list,
            .lights_slice        = scene_lighting.lights_slice,
            .froxel              = culling_data.froxel,
            .cluster_grid_x      = culling_data.cluster_grid_x,
            .cluster_grid_y      = culling_data.cluster_grid_y,
            .cluster_grid_z      = culling_data.cluster_grid_z,
            .num_lights          = scene_lighting.total_light_count,
            .view                = view,
            .scene               = forward_scene,
            .extent              = {width, height},
            .color_format        = GPUTextureFormat::RGBA16FLOAT,
            .depth_format        = GPUTextureFormat::DEPTH32FLOAT,
            .color_load_op       = GPULoadOp::CLEAR,
            .depth_load_op       = GPULoadOp::CLEAR,
        };
        auto fp_data = forward_pass.add(builder, fp_params);

        const uint          bytes_per_row = align_up_256(width * 8u);
        const GPUSize64     readback_size = static_cast<GPUSize64>(bytes_per_row) * height;
        GPUBufferDescriptor rdesc{};
        rdesc.label        = "lc_forward_pixel_readback";
        rdesc.size         = readback_size;
        rdesc.usage        = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;
        GPUBuffer pixel_rb = device.create_buffer(rdesc);

        builder.add_pass(
            "CopyHDRPixel",
            [&](FrameGraphPassBuilder& pb) {
                (void)pb.read(fp_data.color_target, FrameGraphReadOp::NOP);
                pb.preserve();
            },
            [&](FrameGraphResources& res, FrameGraphContext* fg_ctx) {
                auto tex = res.get<FrameGraphTexture>(fp_data.color_target);
                REQUIRE(tex != nullptr);
                fg_ctx->cmdlist.resource_barrier(state_transition(
                    tex->texture,
                    color_attachment_texture_state(),
                    copy_src_texture_state()));
                GPUTexelCopyTextureInfo src{};
                src.texture = tex->texture;
                src.aspect  = GPUTextureAspect::COLOR;
                GPUTexelCopyBufferInfo dst{};
                dst.buffer         = pixel_rb.handle;
                dst.bytes_per_row  = bytes_per_row;
                dst.rows_per_image = height;
                fg_ctx->cmdlist.copy_texture_to_buffer(src, dst, {width, height, 1});
            });

        auto         command = device.create_command_buffer({});
        ViewUniforms view_uniforms{};
        view_uniforms.init(view, arena);
        auto graph  = builder.build();
        auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms, &scene_lighting};
        graph->execute(&fg_ctx, &fg_allocator);
        command.submit();
        RHI::end_frame();
        device.wait();
        resource_retire.drain();

        pixel_rb.map(GPUMapMode::READ, 0, readback_size);
        const auto    raw   = static_cast<const ubyte*>(pixel_rb.get_mapped_range().data);
        const ushort* pixel = reinterpret_cast<const ushort*>(raw + py * bytes_per_row + px * 8u);
        const float   r     = half_to_float(pixel[0]);
        const float   g     = half_to_float(pixel[1]);
        const float   b     = half_to_float(pixel[2]);
        pixel_rb.unmap();
        pixel_rb.destroy();

        // Bright red point light must strongly illuminate the quad pixel via the 32x32 LINEAR froxel lookup
        CHECK(r > 0.5f);
        CHECK(r > b * 2.0f);
    }

    void verify_spot_light_cone_culling()
    {
        const RenderView   view = make_test_view(320, 180, 0.1f, 100.0f);
        LightCullingConfig cfg{};
        cfg.allocation_mode = LightCullingAllocationMode::COMPACT;

        // Point light at origin with range 15
        RenderScene point_scene{};
        RenderLight pt{};
        pt.type      = RenderLightType::POINT;
        pt.position  = Vector3(0.0f, 0.0f, 0.0f);
        pt.range     = 15.0f;
        pt.color     = Vector3(1.0f);
        pt.intensity = 10.0f;
        point_scene.local_lights.push_back(pt);

        // Narrow spotlight at exact same origin & range pointing strictly +X (right)
        RenderScene spot_scene{};
        RenderLight sp{};
        sp.type             = RenderLightType::SPOT;
        sp.position         = Vector3(0.0f, 0.0f, 0.0f);
        sp.direction        = Vector3(1.0f, 0.0f, 0.0f);
        sp.range            = 15.0f;
        sp.spot_inner_angle = 0.15f;
        sp.spot_outer_angle = 0.25f;
        sp.color            = Vector3(1.0f);
        sp.intensity        = 10.0f;
        spot_scene.local_lights.push_back(sp);

        const auto pt_rb = run_culling(view, point_scene, cfg);
        const auto sp_rb = run_culling(view, spot_scene, cfg);

        CHECK(sp_rb.stats.total_light_refs > 0u);
        CHECK_LT(sp_rb.stats.total_light_refs, pt_rb.stats.total_light_refs);

        // A point strictly behind the spotlight (-X) must be culled out of the spotlight's clusters
        const uint behind_idx = expected_center_cluster(sp_rb.froxel, view, Vector3(-3.0f, 0.0f, 0.0f));
        CHECK_EQ(sp_rb.grid.at(behind_idx).count, 0u);
    }

    void verify_all()
    {
        verify_65_overlapping_lights_fixed_and_compact();
        verify_custom_tile_size_and_linear_depth_end_to_end();
        verify_spot_light_cone_culling();
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        auto& device = RHI::get_current_device();
        arena.tick();

        const RenderView view = make_test_view(desc.width, desc.height, 0.1f, 100.0f);

        // Render a deterministic scene lit by 32x32 LINEAR-depth clustered lights (compact allocation)
        World ecs_world;
        auto  sphere_entity         = ecs_world.create("VisSphere");
        auto& sphere_mesh           = ecs_world.add_component<Mesh>(sphere_entity);
        sphere_mesh.mesh            = MeshAssetHandle(PROCEDURAL_SPHERE_GUID);
        sphere_mesh.material        = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
        auto& sphere_xform          = ecs_world.add_component<TransformLocal>(sphere_entity);
        sphere_xform.position       = Vector3(0.0f, 0.0f, -1.5f);
        sphere_xform.scale          = Vector3(2.4f);
        const Matrix4x4 world_xform = glm::translate(Matrix4x4(1.0f), sphere_xform.position) *
                                      glm::scale(Matrix4x4(1.0f), sphere_xform.scale);
        ecs_world.add_component<TransformWorld>(sphere_entity, TransformWorld{.xform = world_xform});

        RendererCapabilities caps{};
        caps.features               = RendererCapabilityFlag::RASTERIZATION;
        caps.supported_primitives   = PrimitiveSupport::MESH;
        caps.max_directional_lights = 4;
        caps.max_local_lights       = 4096;
        caps.max_samples_per_pixel  = 1;
        caps.supports_hdr           = true;
        render_world->extract(ecs_world, caps);

        RenderScene vis_scene       = render_world->get_scene();
        vis_scene.ambient_intensity = 0.0f;
        vis_scene.ambient_color     = Vector3(0.0f);
        vis_scene.clear_color       = Vector4(0.02f, 0.02f, 0.04f, 1.0f);

        RenderLight red_pt{};
        red_pt.type         = RenderLightType::POINT;
        red_pt.position     = Vector3(-1.4f, 0.8f, 0.6f);
        red_pt.range        = 8.0f;
        red_pt.color        = Vector3(1.0f, 0.2f, 0.1f);
        red_pt.intensity    = 25.0f;
        red_pt.cast_shadows = false;
        vis_scene.local_lights.push_back(red_pt);

        RenderLight blue_pt{};
        blue_pt.type         = RenderLightType::POINT;
        blue_pt.position     = Vector3(1.4f, -0.5f, 0.6f);
        blue_pt.range        = 8.0f;
        blue_pt.color        = Vector3(0.15f, 0.45f, 1.0f);
        blue_pt.intensity    = 25.0f;
        blue_pt.cast_shadows = false;
        vis_scene.local_lights.push_back(blue_pt);

        SceneLighting scene_lighting{};
        scene_lighting.init(vis_scene, arena, device);

        LightCullingConfig cfg{};
        cfg.froxel.tile_size_x        = 32u;
        cfg.froxel.tile_size_y        = 32u;
        cfg.froxel.depth_slices       = 16u;
        cfg.froxel.depth_distribution = FroxelDepthDistribution::LINEAR;
        cfg.allocation_mode           = LightCullingAllocationMode::COMPACT;

        FrameGraphBuilder builder{};

        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        auto culling_data = light_culling_pass.add(builder, view, vis_scene, scene_lighting.lights_slice, cfg);

        struct VisTargetsData
        {
            FrameGraphHandle<FrameGraphTexture> hdr;
            FrameGraphHandle<FrameGraphTexture> depth;
        };
        auto targets = builder.add_pass<VisTargetsData>(
            "VisTargetsAlloc",
            [&](VisTargetsData& data, FrameGraphPassBuilder& pb) {
                GPUTextureDescriptor hdesc{};
                hdesc.label  = "lc_vis_hdr";
                hdesc.size   = {desc.width, desc.height, 1};
                hdesc.format = GPUTextureFormat::RGBA16FLOAT;
                hdesc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.hdr     = pb.create<FrameGraphTexture>(hdesc);

                GPUTextureDescriptor ddesc{};
                ddesc.label  = "lc_vis_depth";
                ddesc.size   = {desc.width, desc.height, 1};
                ddesc.format = GPUTextureFormat::DEPTH32FLOAT;
                ddesc.usage  = GPUTextureUsage::RENDER_ATTACHMENT;
                data.depth   = pb.create<FrameGraphTexture>(ddesc);
            },
            [](const VisTargetsData&, FrameGraphResources&, FrameGraphContext*) {
            });

        ForwardPassParams fp_params{
            .color_target        = targets.hdr,
            .depth_target        = targets.depth,
            .cluster_grid_buffer = culling_data.cluster_grid_buffer,
            .light_index_list    = culling_data.light_index_list,
            .lights_slice        = scene_lighting.lights_slice,
            .froxel              = culling_data.froxel,
            .cluster_grid_x      = culling_data.cluster_grid_x,
            .cluster_grid_y      = culling_data.cluster_grid_y,
            .cluster_grid_z      = culling_data.cluster_grid_z,
            .num_lights          = scene_lighting.total_light_count,
            .view                = view,
            .scene               = vis_scene,
            .extent              = {desc.width, desc.height},
            .color_format        = GPUTextureFormat::RGBA16FLOAT,
            .depth_format        = GPUTextureFormat::DEPTH32FLOAT,
            .color_load_op       = GPULoadOp::CLEAR,
            .depth_load_op       = GPULoadOp::CLEAR,
        };
        auto fp_data = forward_pass.add(builder, fp_params);

        TonemappingSettings tm_settings{};
        tm_settings.exposure = 0.65f;
        auto tm_data         = tonemap_pass.add(builder, fp_data.color_target, {desc.width, desc.height}, {}, tm_settings, get_backbuffer_format(), color_target);

        builder.add_pass(
            "VisPresentPass",
            [&](FrameGraph::PassBuilder& pass) {
                (void)pass.read(tm_data.ldr_output, FrameGraphReadOp::NOP);
                pass.preserve();
            },
            [this, ldr = tm_data.ldr_output](FrameGraph::Resources& res, FrameGraphContext* fg_ctx) {
                auto tex = res.get<FrameGraph::Texture>(ldr);
                postprocessing(fg_ctx->cmdlist, tex->texture);
            });

        auto         command = device.create_command_buffer({});
        ViewUniforms view_uniforms{};
        view_uniforms.init(view, arena);
        auto graph  = builder.build();
        auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms, &scene_lighting};
        graph->execute(&fg_ctx, &fg_allocator);
        command.submit();
    }
};

#ifdef __APPLE__
TEST_CASE("rhi::metal::light_culling" * doctest::description("Verify clustered light culling overflow telemetry, compaction, custom froxel config, and spot cone culling on Metal"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 320;
    desc.height        = 180;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    LightCullingTestApp(desc).run();
}
#endif

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::light_culling" * doctest::description("Verify clustered light culling overflow telemetry, compaction, custom froxel config, and spot cone culling on Vulkan"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 320;
    desc.height        = 180;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    LightCullingTestApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::light_culling" * doctest::description("Verify clustered light culling overflow telemetry, compaction, custom froxel config, and spot cone culling on D3D12"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 320;
    desc.height        = 180;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    LightCullingTestApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::light_culling" * doctest::description("Verify clustered light culling overflow telemetry, compaction, custom froxel config, and spot cone culling on SoftGPU"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 320;
    desc.height        = 180;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    LightCullingTestApp(desc).run();
}
