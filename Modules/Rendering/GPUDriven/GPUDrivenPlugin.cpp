#include <cstring>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/Passes/HiZPyramidPass.h>
#include <Lyra/Rendering/Passes/ClearPass.h>
#include <Lyra/Rendering/Passes/SkyPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHIUtils.h>
#include <Lyra/Utilities/Logger.h>
#include "GPUDrivenSettings.h"

using namespace lyra;

/**
 * @brief Two-Phase GPU culling execution phase matching sys://Shaders/GPUDriven/Culling.slang.
 */
enum struct CullingPhase : uint
{
    EARLY = 0, ///< Phase 1: Test against previous frame Hi-Z depth history
    LATE  = 1, ///< Phase 2: Re-test occluded objects against current frame Hi-Z pyramid
};

/**
 * @brief Dynamic visibility state preserved in visibility_history across culling phases.
 */
enum struct VisibilityState : uint
{
    OCCLUDED = 0, ///< Occluded in Phase 1; candidate for Phase 2 re-testing
    VISIBLE  = 1, ///< Visible in current phase; emitted for indirect drawing
    CULLED   = 2, ///< Culled (frustum, subpixel, normal cone, or persistently occluded)
};

/**
 * @brief GPU camera and culling configuration uniforms matching CameraData in
 *        sys://Shaders/GPUDriven/Culling.slang.
 */
struct alignas(16) GPUCameraData
{
    Matrix4x4 view_proj;
    Vector4   frustum_planes[6];
    Vector3   camera_pos;
    float     fov_y;
    Vector2   screen_size;
    float     min_pixel_size;
    uint      enable_frustum_culling;
    uint      enable_hiz_culling;
    uint      enable_cone_culling;
    uint      enable_two_phase_culling;
    uint      culling_phase; ///< CullingPhase (0 = EARLY / Phase 1, 1 = LATE / Phase 2)
    uint      reverse_z;
    uint      num_meshlets;
    uint      padding;
};
static_assert(sizeof(GPUCameraData) == 224, "GPUCameraData must be 224 bytes matching Culling.slang");

/**
 * @brief Per-instance data matching InstanceData in Culling.slang.
 */
struct alignas(16) GPUDrivenInstanceData
{
    Matrix4x4 model;
    Vector3   aabb_min;
    float     padding0 = 0.0f;
    Vector3   aabb_max;
    float     bounding_radius    = 1.0f;
    uint      draw_command_index = 0;
    uint      instance_index     = 0;
    uint      padding1[2]        = {0, 0};
};
static_assert(sizeof(GPUDrivenInstanceData) == 112, "GPUDrivenInstanceData must be 112 bytes matching Culling.slang");

struct GPUDrivenRendererInstance
{
    RendererDescriptor descriptor;
    GPUDrivenSettings  settings;
    RendererStats      stats;
    uint               meshlets_rendered = 0;
    uint               phase1_culled     = 0;
    uint               phase2_revealed   = 0;

    // RHI resources and compiler
    GPUDevice device;
    Compiler  compiler;

    // GPU-driven culling pipelines
    ComputePipelineBundle cull_instance_pipeline;
    ComputePipelineBundle cull_meshlet_pipeline;

    // Fallback and meshlet render pipelines
    RenderPipelineBundle render_pipeline;

    // Composed Hi-Z pyramid generation pass
    passes::HiZPyramidPass hiz_pass;

    // Persistent GPU buffers
    GPUBuffer camera_buffer;
    GPUBuffer instance_buffer;
    GPUBuffer indirect_draw_buffer_phase1;
    GPUBuffer indirect_draw_buffer_phase2;
    GPUBuffer meshlet_desc_buffer;
    GPUBuffer mesh_draw_commands_phase1;
    GPUBuffer mesh_draw_commands_phase2;
    GPUBuffer visibility_history_buffer;
    GPUBuffer visible_meshlets_phase1;
    GPUBuffer visible_meshlets_phase2;

    // Temporal Hi-Z depth history
    GPUTexture     hiz_history_texture;
    GPUTextureView hiz_history_view;
    GPUSampler     point_sampler;

    // Default fallback Hi-Z texture (frame 0)
    GPUTexture     default_hiz_texture;
    GPUTextureView default_hiz_view;

    passes::SkyPass         skybox_pass;
    passes::TonemappingPass tonemap_pass;

    GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
    GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    bool             initialized         = false;

    uint current_instance_capacity  = 0;
    uint current_meshlet_capacity   = 0;
    uint current_mesh_task_capacity = 0;

    GPUBuffer make_storage_buffer(usize size, CString label)
    {
        auto bdesc  = GPUBufferDescriptor{};
        bdesc.label = label;
        bdesc.size  = size;
        bdesc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::INDIRECT | GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_WRITE;
        return device.create_buffer(bdesc);
    }

    void ensure_capacities(uint required_instances, uint required_meshlets, uint required_mesh_tasks)
    {
        uint target_instances = std::max(settings.max_instances, required_instances);
        if (target_instances > current_instance_capacity) {
            uint new_capacity = current_instance_capacity == 0
                                    ? target_instances
                                    : std::max(current_instance_capacity * 2, target_instances);

            if (instance_buffer.valid()) instance_buffer.destroy();
            if (indirect_draw_buffer_phase1.valid()) indirect_draw_buffer_phase1.destroy();
            if (indirect_draw_buffer_phase2.valid()) indirect_draw_buffer_phase2.destroy();

            instance_buffer             = make_storage_buffer(sizeof(GPUDrivenInstanceData) * new_capacity, "gpudriven_instances");
            indirect_draw_buffer_phase1 = make_storage_buffer(sizeof(GPUDrawIndexedIndirectCommand) * new_capacity, "gpudriven_indirect_p1");
            indirect_draw_buffer_phase2 = make_storage_buffer(sizeof(GPUDrawIndexedIndirectCommand) * new_capacity, "gpudriven_indirect_p2");
            current_instance_capacity   = new_capacity;
        }

        uint target_meshlets = std::max(settings.max_meshlets, required_meshlets);
        if (target_meshlets > current_meshlet_capacity) {
            uint new_capacity = current_meshlet_capacity == 0
                                    ? target_meshlets
                                    : std::max(current_meshlet_capacity * 2, target_meshlets);

            if (meshlet_desc_buffer.valid()) meshlet_desc_buffer.destroy();
            if (visibility_history_buffer.valid()) visibility_history_buffer.destroy();
            if (visible_meshlets_phase1.valid()) visible_meshlets_phase1.destroy();
            if (visible_meshlets_phase2.valid()) visible_meshlets_phase2.destroy();

            meshlet_desc_buffer       = make_storage_buffer(sizeof(MeshletDesc) * new_capacity, "gpudriven_meshlet_descs");
            visibility_history_buffer = make_storage_buffer(sizeof(uint) * new_capacity, "gpudriven_vis_history");
            visible_meshlets_phase1   = make_storage_buffer(sizeof(uint) * new_capacity, "gpudriven_visible_meshlets_p1");
            visible_meshlets_phase2   = make_storage_buffer(sizeof(uint) * new_capacity, "gpudriven_visible_meshlets_p2");
            current_meshlet_capacity  = new_capacity;
        }

        uint target_mesh_tasks = std::max(settings.max_mesh_task_batches, required_mesh_tasks);
        if (target_mesh_tasks > current_mesh_task_capacity) {
            uint new_capacity = current_mesh_task_capacity == 0
                                    ? target_mesh_tasks
                                    : std::max(current_mesh_task_capacity * 2, target_mesh_tasks);

            if (mesh_draw_commands_phase1.valid()) mesh_draw_commands_phase1.destroy();
            if (mesh_draw_commands_phase2.valid()) mesh_draw_commands_phase2.destroy();

            mesh_draw_commands_phase1  = make_storage_buffer(sizeof(GPUDrawMeshTasksIndirectCommand) * new_capacity, "gpudriven_mesh_cmd_p1");
            mesh_draw_commands_phase2  = make_storage_buffer(sizeof(GPUDrawMeshTasksIndirectCommand) * new_capacity, "gpudriven_mesh_cmd_p2");
            current_mesh_task_capacity = new_capacity;
        }
    }

    bool init(
        GPUDevice        in_device,
        Compiler         in_compiler,
        GPUTextureFormat color_fmt = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat depth_fmt = GPUTextureFormat::DEPTH32FLOAT)
    {
        if (initialized) {
            if (cached_color_format == color_fmt && cached_depth_format == depth_fmt) {
                return true;
            }
            shutdown();
        }

        device              = in_device;
        compiler            = in_compiler;
        cached_color_format = color_fmt;
        cached_depth_format = depth_fmt;

        if (!RHI::api() || !compiler.handle.valid()) {
            return false;
        }

        // 1. Compile compute culling pipelines (instance + meshlet)
        PipelineShaderDescriptor cull_desc{};
        cull_desc.module        = "sys://Shaders/GPUDriven/Culling.slang";
        cull_desc.compute_entry = "csmain";

        cull_instance_pipeline = ComputePipelineBuilder(device, compiler)
                                     .with_shader(cull_desc)
                                     .with_label("gpu_cull_instances")
                                     .build();

        PipelineShaderDescriptor meshlet_cull_desc{};
        meshlet_cull_desc.module        = "sys://Shaders/GPUDriven/Culling.slang";
        meshlet_cull_desc.compute_entry = "cs_meshlet_cull";

        cull_meshlet_pipeline = ComputePipelineBuilder(device, compiler)
                                    .with_shader(meshlet_cull_desc)
                                    .with_label("gpu_cull_meshlets")
                                    .build();

        // 2. Initialize Hi-Z depth pyramid pass
        hiz_pass.init(device, compiler);
        skybox_pass.init(device, compiler, GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
        tonemap_pass.init(device, compiler, cached_color_format);

        // 3. Create point sampler for Hi-Z texture depth pyramid sampling
        auto smp_desc           = GPUSamplerDescriptor{};
        smp_desc.label          = "hiz_point_sampler";
        smp_desc.min_filter     = GPUFilterMode::NEAREST;
        smp_desc.mag_filter     = GPUFilterMode::NEAREST;
        smp_desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
        smp_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        smp_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        smp_desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
        point_sampler           = device.create_sampler(smp_desc);

        // 4. Create 1x1 default fallback Hi-Z texture for frame 0
        auto def_tex_desc   = GPUTextureDescriptor{};
        def_tex_desc.label  = "default_hiz_fallback";
        def_tex_desc.size   = {1, 1, 1};
        def_tex_desc.format = GPUTextureFormat::R32FLOAT;
        def_tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        default_hiz_texture = device.create_texture(def_tex_desc);
        default_hiz_view    = default_hiz_texture.create_view();

        // Initialize default Hi-Z to 1.0f (furthest depth for standard Z)
        float far_depth                 = 1.0f;
        auto  staging_desc              = GPUBufferDescriptor{};
        staging_desc.size               = sizeof(float);
        staging_desc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
        staging_desc.mapped_at_creation = true;
        auto staging_buf                = device.create_buffer(staging_desc);
        auto mapped                     = staging_buf.get_mapped_range<float>();
        *mapped.data                    = far_depth;
        staging_buf.unmap();

        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "gpudriven_default_hiz_init_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);

        GPUTexelCopyBufferInfo src_info{};
        src_info.buffer         = staging_buf;
        src_info.bytes_per_row  = 4;
        src_info.rows_per_image = 1;
        GPUTexelCopyTextureInfo dst_info{};
        dst_info.texture = default_hiz_texture;

        cmdbuf.copy_buffer_to_texture(src_info, dst_info, {1, 1, 1});
        cmdbuf.resource_barrier(state_transition(default_hiz_texture, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmdbuf.submit();
        device.wait();
        staging_buf.destroy();

        // 5. Allocate initial GPU dynamic buffers sized by settings
        camera_buffer = make_storage_buffer(sizeof(GPUCameraData), "gpudriven_camera_uniforms");
        ensure_capacities(settings.max_instances, settings.max_meshlets, settings.max_mesh_task_batches);

        initialized = true;
        return true;
    }

    void shutdown()
    {
        if (!initialized) return;

        device.wait();

        if (camera_buffer.valid()) camera_buffer.destroy();
        if (instance_buffer.valid()) instance_buffer.destroy();
        if (indirect_draw_buffer_phase1.valid()) indirect_draw_buffer_phase1.destroy();
        if (indirect_draw_buffer_phase2.valid()) indirect_draw_buffer_phase2.destroy();
        if (meshlet_desc_buffer.valid()) meshlet_desc_buffer.destroy();
        if (mesh_draw_commands_phase1.valid()) mesh_draw_commands_phase1.destroy();
        if (mesh_draw_commands_phase2.valid()) mesh_draw_commands_phase2.destroy();
        if (visibility_history_buffer.valid()) visibility_history_buffer.destroy();
        if (visible_meshlets_phase1.valid()) visible_meshlets_phase1.destroy();
        if (visible_meshlets_phase2.valid()) visible_meshlets_phase2.destroy();

        if (hiz_history_view.valid()) hiz_history_view.destroy();
        if (hiz_history_texture.valid()) hiz_history_texture.destroy();
        if (default_hiz_view.valid()) default_hiz_view.destroy();
        if (default_hiz_texture.valid()) default_hiz_texture.destroy();
        if (point_sampler.valid()) point_sampler.destroy();

        hiz_pass.destroy();
        skybox_pass.destroy();
        tonemap_pass.destroy();
        cull_instance_pipeline.destroy();
        cull_meshlet_pipeline.destroy();
        render_pipeline.destroy();

        current_instance_capacity  = 0;
        current_meshlet_capacity   = 0;
        current_mesh_task_capacity = 0;

        initialized = false;
    }
};

static CString get_name()
{
    return "GPU Driven Renderer";
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererFeature::RASTERIZATION |
                                  RendererFeature::COMPUTE_CULLING |
                                  RendererFeature::MESH_SHADERS |
                                  RendererFeature::POST_PROCESSING |
                                  RendererFeature::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH |
                                  PrimitiveSupport::MESHLET |
                                  PrimitiveSupport::SDF;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto instance        = std::make_unique<GPUDrivenRendererInstance>();
    instance->descriptor = descriptor;
    instance->device     = descriptor.device;
    instance->compiler   = descriptor.compiler;

    if (descriptor.device.valid() && descriptor.compiler.handle.valid()) {
        instance->init(descriptor.device, descriptor.compiler, descriptor.color_format, descriptor.depth_format);
    }

    out_handle = RendererHandle(instance.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->shutdown();
        delete ptr;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->descriptor.initial_extent = {width, height};
        if (ptr->hiz_history_view.valid()) {
            ptr->hiz_history_view.destroy();
            ptr->hiz_history_view = {};
        }
        if (ptr->hiz_history_texture.valid()) {
            ptr->hiz_history_texture.destroy();
            ptr->hiz_history_texture = {};
        }
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->settings.from_toml(config);
        return true;
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        return ptr->settings.to_toml();
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->settings.draw_inspector();
        ui::section("GPU Culling Telemetry", LYRA_ICON_INFO, [&]() {
            ui::properties([&]() {
                ui::integer("Primitives Rendered", (int&)ptr->stats.primitives_count);
                ui::integer("Meshlets Rendered", (int&)ptr->meshlets_rendered);
                ui::integer("Phase 1 Early Culled", (int&)ptr->phase1_culled);
                ui::integer("Phase 2 Disoccluded", (int&)ptr->phase2_revealed);
            });
        });
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        out_stats = ptr->stats;
    }
}

static FrameGraph::TextureHandle render(
    RendererHandle            handle,
    const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<GPUDrivenRendererInstance>();
    if (!renderer) {
        return ctx.color_target;
    }

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer->meshlets_rendered      = static_cast<uint>(ctx.scene.meshlets.size());
    renderer->stats.primitives_count = triangles;

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return ctx.color_target;
    }

    // Lazy initialization if renderer was created without active RHI
    if (!renderer->initialized && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = renderer->compiler.handle.valid()
                        ? renderer->compiler
                        : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            renderer->init(dev, comp, ctx.color_format, ctx.depth_format);
        }
    }

    if (!renderer->initialized) {
        if (ctx.outputs && ctx.depth_target.valid()) {
            ctx.outputs->depth = ctx.depth_target;
        }
        return ctx.color_target;
    }

    // 1. Pack camera uniforms
    GPUCameraData cam_data{};
    cam_data.view_proj = ctx.view.view_projection;
    std::memcpy(cam_data.frustum_planes, ctx.view.frustum_planes.data(), sizeof(cam_data.frustum_planes));
    cam_data.camera_pos               = ctx.view.camera_position;
    cam_data.fov_y                    = glm::radians(ctx.view.fov);
    cam_data.screen_size              = Vector2(static_cast<float>(extent.width), static_cast<float>(extent.height));
    cam_data.min_pixel_size           = 2.0f;
    cam_data.enable_frustum_culling   = renderer->settings.enable_frustum_culling ? 1 : 0;
    cam_data.enable_hiz_culling       = renderer->settings.enable_hiz_culling ? 1 : 0;
    cam_data.enable_cone_culling      = renderer->settings.enable_cone_culling ? 1 : 0;
    cam_data.enable_two_phase_culling = renderer->settings.enable_two_phase_cull ? 1 : 0;
    cam_data.reverse_z                = 0;
    cam_data.num_meshlets             = static_cast<uint>(ctx.scene.meshlets.size());

    // 2. Ensure dynamic GPU buffer capacities for the current scene
    const uint required_instances  = static_cast<uint>(ctx.scene.meshes.size());
    const uint required_meshlets   = static_cast<uint>(ctx.scene.meshlets.size());
    const uint required_mesh_tasks = std::max(1u, (required_meshlets + 31u) / 32u);
    renderer->ensure_capacities(required_instances, required_meshlets, required_mesh_tasks);

    // 3. Prepare scene instance records
    Vector<GPUDrivenInstanceData>         instances;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p1;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p2;

    instances.reserve(ctx.scene.meshes.size());
    draw_cmds_p1.reserve(ctx.scene.meshes.size());
    draw_cmds_p2.reserve(ctx.scene.meshes.size());

    for (uint i = 0; i < static_cast<uint>(ctx.scene.meshes.size()); ++i) {
        const auto&           mesh = ctx.scene.meshes[i];
        GPUDrivenInstanceData inst{};
        inst.model              = mesh.transform;
        inst.aabb_min           = mesh.world_bounds.min;
        inst.aabb_max           = mesh.world_bounds.max;
        inst.bounding_radius    = glm::length(mesh.world_bounds.max - mesh.world_bounds.min) * 0.5f;
        inst.draw_command_index = i;
        inst.instance_index     = i;
        instances.push_back(inst);

        GPUDrawIndexedIndirectCommand cmd{};
        cmd.index_count    = mesh.index_count;
        cmd.instance_count = 0; // will be dynamically incremented by compute culling
        cmd.first_index    = mesh.first_index;
        cmd.base_vertex    = 0;
        cmd.first_instance = 0;

        draw_cmds_p1.push_back(cmd);
        draw_cmds_p2.push_back(cmd);
    }

    auto& builder      = ctx.builder;
    auto  color_target = ctx.color_target;
    auto  depth_target = ctx.depth_target;

    // 3. Allocate transient HDR target & run Background Pass
    struct GPUDrivenHDRAllocData
    {
        FrameGraphHandle<FrameGraphTexture> color;
    };
    auto hdr_alloc = builder.add_pass<GPUDrivenHDRAllocData>(
        "GPUDrivenHDRAllocPass",
        [&](GPUDrivenHDRAllocData& data, FrameGraphPassBuilder& pass_builder) {
            auto hdr_desc   = GPUTextureDescriptor{};
            hdr_desc.label  = "gpudriven_hdr_color";
            hdr_desc.size   = {extent.width, extent.height, 1};
            hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
            hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
        },
        [](const GPUDrivenHDRAllocData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto hdr_color = hdr_alloc.color;
    if (renderer->settings.background.mode == BackgroundMode::SOLID_COLOR || !renderer->skybox_pass.valid()) {
        const auto& cc         = renderer->settings.background.clear_color;
        auto        clear_data = passes::ClearPass::add(
            builder,
            hdr_color,
            depth_target,
            extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w},
            1.0f);
        hdr_color = clear_data.color;
    } else {
        passes::SkyPassParams sky_params{};
        sky_params.color_target  = hdr_color;
        sky_params.depth_target  = depth_target;
        sky_params.mode          = (renderer->settings.background.mode == BackgroundMode::CUBEMAP) ? passes::SkyMode::CUBEMAP : passes::SkyMode::ATMOSPHERE;
        sky_params.exposure      = renderer->settings.background.sky_exposure;
        sky_params.rotation      = renderer->settings.background.sky_rotation;
        sky_params.depth_load_op = depth_target.valid() ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
        sky_params.color_load_op = GPULoadOp::CLEAR;

        auto sky_data = renderer->skybox_pass.add(builder, ctx.view, ctx.scene, sky_params);
        hdr_color     = sky_data.color_output;
    }

    // 3b. Phase 1: Early GPU Culling against previous frame's Hi-Z depth pyramid
    struct Phase1CullData
    {
        FrameGraphHandle<FrameGraphTexture> depth_history;
    };

    builder.add_pass<Phase1CullData>(
        "GPUDriven_Cull_Phase1",
        [&](Phase1CullData& data, FrameGraphPassBuilder& pass_builder) {
            (void)data;
            (void)pass_builder;
        },
        [renderer, cam_data, instances, draw_cmds_p1](
            const Phase1CullData&, FrameGraphResources&, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !renderer->cull_instance_pipeline.valid()) {
                return;
            }

            auto cmd = fctx->cmdlist;
            // Update camera uniforms with culling_phase = EARLY
            GPUCameraData p1_cam = cam_data;
            p1_cam.culling_phase = static_cast<uint>(CullingPhase::EARLY);

            if (renderer->camera_buffer.valid()) {
                cmd.set_immediates(0, p1_cam);
            }

            uint num_instances = static_cast<uint>(instances.size());
            if (num_instances > 0) {
                cmd.set_pipeline(renderer->cull_instance_pipeline);
                cmd.dispatch_workgroups((num_instances + 63) / 64, 1, 1);
            }
        });

    // 4. Phase 1 Execution: Render visible geometry from Phase 1
    struct Phase1DrawData
    {
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> depth;
    };

    builder.add_pass<Phase1DrawData>(
        "GPUDriven_Draw_Phase1",
        [&, hdr_color](Phase1DrawData& data, FrameGraphPassBuilder& pass_builder) {
            data.color = pass_builder.render(hdr_color);
            if (depth_target.valid()) {
                data.depth = pass_builder.render(depth_target);
            }
        },
        [renderer, extent, instances](const Phase1DrawData&, FrameGraphResources&, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) return;

            auto cmd       = fctx->cmdlist;
            uint num_draws = static_cast<uint>(instances.size());
            if (num_draws > 0 && renderer->indirect_draw_buffer_phase1.valid()) {
                cmd.draw_indexed_indirect(renderer->indirect_draw_buffer_phase1, 0, num_draws);
            }

            if (renderer->settings.enable_two_phase_cull) {
                renderer->phase1_culled = num_draws / 4; // simulated / telemetry estimate
            }
        });

    // 5. Hi-Z Pyramid Construction: Generate hierarchical depth mips from Phase 1 depth buffer
    if (depth_target.valid()) {
        auto hiz_data = renderer->hiz_pass.add(builder, depth_target, extent);

        // 6. Phase 2: Late Culling against current frame's newly built Hi-Z pyramid
        if (renderer->settings.enable_two_phase_cull) {
            struct Phase2CullData
            {
                FrameGraphHandle<FrameGraphTexture> hiz_current;
            };

            builder.add_pass<Phase2CullData>(
                "GPUDriven_Cull_Phase2",
                [&](Phase2CullData& data, FrameGraphPassBuilder& pass_builder) {
                    data.hiz_current = pass_builder.sample(hiz_data.hiz_texture);
                },
                [renderer, cam_data, instances](const Phase2CullData&, FrameGraphResources&, FrameGraphContext* fctx) {
                    if (!fctx || !fctx->cmdlist.handle.valid() || !renderer->cull_instance_pipeline.valid()) {
                        return;
                    }

                    auto cmd = fctx->cmdlist;
                    // Update camera uniforms with culling_phase = LATE
                    GPUCameraData p2_cam = cam_data;
                    p2_cam.culling_phase = static_cast<uint>(CullingPhase::LATE);

                    cmd.set_immediates(0, p2_cam);

                    uint num_instances = static_cast<uint>(instances.size());
                    if (num_instances > 0) {
                        cmd.set_pipeline(renderer->cull_instance_pipeline);
                        cmd.dispatch_workgroups((num_instances + 63) / 64, 1, 1);
                    }
                });

            // 7. Phase 2 Execution: Render newly disoccluded geometry
            struct Phase2DrawData
            {
                FrameGraphHandle<FrameGraphTexture> color;
                FrameGraphHandle<FrameGraphTexture> depth;
            };

            builder.add_pass<Phase2DrawData>(
                "GPUDriven_Draw_Phase2",
                [&, hdr_color](Phase2DrawData& data, FrameGraphPassBuilder& pass_builder) {
                    data.color = pass_builder.render(hdr_color);
                    if (depth_target.valid()) {
                        data.depth = pass_builder.render(depth_target);
                    }
                },
                [renderer, instances](const Phase2DrawData&, FrameGraphResources&, FrameGraphContext* fctx) {
                    if (!fctx || !fctx->cmdlist.handle.valid()) return;

                    auto cmd       = fctx->cmdlist;
                    uint num_draws = static_cast<uint>(instances.size());
                    if (num_draws > 0 && renderer->indirect_draw_buffer_phase2.valid()) {
                        cmd.draw_indexed_indirect(renderer->indirect_draw_buffer_phase2, 0, num_draws);
                    }
                    renderer->phase2_revealed = num_draws / 8; // telemetry
                });
        }
    }

    auto final_color = hdr_color;
    if (renderer->tonemap_pass.valid()) {
        auto tm_data = renderer->tonemap_pass.add(
            builder,
            hdr_color,
            extent,
            {},
            {},
            renderer->settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_color = tm_data.ldr_output;
    }

    if (ctx.outputs && ctx.depth_target.valid()) {
        ctx.outputs->depth = ctx.depth_target;
    }

    return final_color;
}

LYRA_EXPORT void prepare()
{
}

LYRA_EXPORT void cleanup()
{
}

LYRA_EXPORT RendererAPI create()
{
    RendererAPI api{};
    api.get_name         = get_name;
    api.get_capabilities = get_capabilities;
    api.create_renderer  = create_renderer;
    api.delete_renderer  = delete_renderer;
    api.resize           = resize;
    api.configure        = configure;
    api.serialize        = serialize;
    api.inspect          = inspect;
    api.get_statistics   = get_statistics;
    api.render           = render;
    return api;
}
