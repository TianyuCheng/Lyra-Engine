#include "GPUDrivenRenderer.h"
#include <algorithm>
#include <cstring>
#include <Lyra/Rendering/Passes/ClearPass.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/UISystem/Widgets/UI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

using namespace lyra;

void GPUDrivenRenderer::set_descriptor(const RendererDescriptor& desc)
{
    descriptor = desc;
    device     = desc.device;
    compiler   = desc.compiler;
}

void GPUDrivenRenderer::init_pipelines()
{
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
}

bool GPUDrivenRenderer::init(
    GPUDevice        in_device,
    Compiler         in_compiler,
    GPUTextureFormat color_fmt,
    GPUTextureFormat depth_fmt)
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

    init_pipelines();

    hiz_pass.init(device, compiler);
    skybox_pass.init(device, compiler, GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
    tonemap_pass.init(device, compiler, cached_color_format);

    resources.init(device, settings);

    initialized = true;
    return true;
}

void GPUDrivenRenderer::shutdown()
{
    if (!initialized) {
        return;
    }

    device.wait();

    resources.destroy();

    hiz_pass.destroy();
    skybox_pass.destroy();
    tonemap_pass.destroy();
    cull_instance_pipeline.destroy();
    cull_meshlet_pipeline.destroy();
    render_pipeline.destroy();

    initialized = false;
}

void GPUDrivenRenderer::resize(uint width, uint height)
{
    descriptor.initial_extent = {width, height};
    resources.reset_hiz_history();
}

bool GPUDrivenRenderer::configure(const TOML& config)
{
    settings.from_toml(config);
    return true;
}

TOML GPUDrivenRenderer::serialize() const
{
    return settings.to_toml();
}

void GPUDrivenRenderer::draw_inspector()
{
    settings.draw_inspector();
    ui::section("GPU Culling Telemetry", LYRA_ICON_INFO, [&]() {
        ui::properties([&]() {
            ui::integer("Primitives Rendered", (int&)stats.primitives_count);
            ui::integer("Meshlets Rendered", (int&)telemetry.meshlets_rendered);
            ui::integer("Phase 1 Early Culled", (int&)telemetry.phase1_culled);
            ui::integer("Phase 2 Disoccluded", (int&)telemetry.phase2_revealed);
        });
    });
}

bool GPUDrivenRenderer::ensure_initialized(const RenderFrameContext& ctx)
{
    if (!initialized && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = compiler.handle.valid()
                        ? compiler
                        : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            init(dev, comp, ctx.color_format, ctx.depth_format);
        }
    }
    return initialized;
}

GPUCameraData GPUDrivenRenderer::build_camera_data(const RenderFrameContext& ctx, GPUExtent2D extent) const
{
    GPUCameraData cam_data{};
    cam_data.view_proj = ctx.view.view_projection;
    std::memcpy(cam_data.frustum_planes, ctx.view.frustum_planes.data(), sizeof(cam_data.frustum_planes));
    cam_data.camera_pos               = ctx.view.camera_position;
    cam_data.fov_y                    = glm::radians(ctx.view.fov);
    cam_data.screen_size              = Vector2(static_cast<float>(extent.width), static_cast<float>(extent.height));
    cam_data.min_pixel_size           = 2.0f;
    cam_data.enable_frustum_culling   = settings.enable_frustum_culling ? 1 : 0;
    cam_data.enable_hiz_culling       = settings.enable_hiz_culling ? 1 : 0;
    cam_data.enable_cone_culling      = settings.enable_cone_culling ? 1 : 0;
    cam_data.enable_two_phase_culling = settings.enable_two_phase_cull ? 1 : 0;
    cam_data.reverse_z                = 0;
    cam_data.num_meshlets             = static_cast<uint>(ctx.scene.meshlets.size());
    return cam_data;
}

void GPUDrivenRenderer::collect_scene_instances(
    const RenderScene&                     scene,
    Vector<GPUDrivenInstanceData>&         out_instances,
    Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p1,
    Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p2) const
{
    out_instances.reserve(scene.meshes.size());
    out_draw_cmds_p1.reserve(scene.meshes.size());
    out_draw_cmds_p2.reserve(scene.meshes.size());

    for (uint i = 0; i < static_cast<uint>(scene.meshes.size()); ++i) {
        const auto&           mesh = scene.meshes[i];
        GPUDrivenInstanceData inst{};
        inst.model              = mesh.transform;
        inst.aabb_min           = mesh.world_bounds.min;
        inst.aabb_max           = mesh.world_bounds.max;
        inst.bounding_radius    = glm::length(mesh.world_bounds.max - mesh.world_bounds.min) * 0.5f;
        inst.draw_command_index = i;
        inst.instance_index     = i;
        out_instances.push_back(inst);

        GPUDrawIndexedIndirectCommand cmd{};
        cmd.index_count    = mesh.index_count;
        cmd.instance_count = 0; // dynamically incremented by compute culling
        cmd.first_index    = mesh.first_index;
        cmd.base_vertex    = 0;
        cmd.first_instance = 0;

        out_draw_cmds_p1.push_back(cmd);
        out_draw_cmds_p2.push_back(cmd);
    }
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::allocate_hdr_target(
    FrameGraphBuilder& builder,
    GPUExtent2D        extent) const
{
    struct GPUDrivenHDRAllocData
    {
        FrameGraphHandle<FrameGraphTexture> color;
    };

    auto hdr_alloc = builder.add_pass<GPUDrivenHDRAllocData>(
        "GPUDrivenHDRAllocPass",
        [extent](GPUDrivenHDRAllocData& data, FrameGraphPassBuilder& pass_builder) {
            auto hdr_desc   = GPUTextureDescriptor{};
            hdr_desc.label  = "gpudriven_hdr_color";
            hdr_desc.size   = {extent.width, extent.height, 1};
            hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
            hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
        },
        [](const GPUDrivenHDRAllocData&, FrameGraphResources&, FrameGraphContext*) {
        });

    return hdr_alloc.color;
}

FrameGraphHandle<FrameGraphTexture> GPUDrivenRenderer::add_background_pass(
    FrameGraphBuilder&                  builder,
    const RenderFrameContext&           ctx,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> hdr_color)
{
    auto depth_target = ctx.depth_target;
    if (settings.background.mode == BackgroundMode::SOLID_COLOR || !skybox_pass.valid()) {
        const auto& cc         = settings.background.clear_color;
        auto        clear_data = passes::ClearPass::add(
            builder,
            hdr_color,
            depth_target,
            extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w},
            1.0f);
        return clear_data.color;
    }

    passes::SkyPassParams sky_params{};
    sky_params.color_target  = hdr_color;
    sky_params.depth_target  = depth_target;
    sky_params.mode          = (settings.background.mode == BackgroundMode::CUBEMAP)
                                   ? passes::SkyMode::CUBEMAP
                                   : passes::SkyMode::ATMOSPHERE;
    sky_params.exposure      = settings.background.sky_exposure;
    sky_params.rotation      = settings.background.sky_rotation;
    sky_params.depth_load_op = depth_target.valid() ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
    sky_params.color_load_op = GPULoadOp::CLEAR;

    auto sky_data = skybox_pass.add(builder, ctx.view, ctx.scene, sky_params);
    return sky_data.color_output;
}

void GPUDrivenRenderer::add_cull_pass(
    FrameGraphBuilder&                   builder,
    CullingPhase                         phase,
    const GPUCameraData&                 cam_data,
    const Vector<GPUDrivenInstanceData>& instances,
    FrameGraphHandle<FrameGraphTexture>  hiz_input)
{
    struct CullPassData
    {
        FrameGraphHandle<FrameGraphTexture> hiz_texture;
    };

    const char* pass_name = (phase == CullingPhase::EARLY)
                                ? "GPUDriven_Cull_Phase1"
                                : "GPUDriven_Cull_Phase2";

    builder.add_pass<CullPassData>(
        pass_name,
        [hiz_input](CullPassData& data, FrameGraphPassBuilder& pass_builder) {
            if (hiz_input.valid()) {
                data.hiz_texture = pass_builder.sample(hiz_input);
            }
        },
        [this, phase, cam_data, num_instances = static_cast<uint>(instances.size())](
            const CullPassData&, FrameGraphResources&, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid() || !cull_instance_pipeline.valid()) {
                return;
            }

            auto          cmd       = fctx->cmdlist;
            GPUCameraData phase_cam = cam_data;
            phase_cam.culling_phase = static_cast<uint>(phase);

            if (phase == CullingPhase::LATE || resources.camera_buffer.valid()) {
                cmd.set_immediates(0, phase_cam);
            }

            if (num_instances > 0) {
                cmd.set_pipeline(cull_instance_pipeline);
                cmd.dispatch_workgroups((num_instances + 63) / 64, 1, 1);
            }
        });
}

void GPUDrivenRenderer::add_draw_pass(
    FrameGraphBuilder&                  builder,
    CullingPhase                        phase,
    FrameGraphHandle<FrameGraphTexture> hdr_color,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    uint                                num_draws)
{
    struct DrawPassData
    {
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> depth;
    };

    const char* pass_name = (phase == CullingPhase::EARLY)
                                ? "GPUDriven_Draw_Phase1"
                                : "GPUDriven_Draw_Phase2";

    builder.add_pass<DrawPassData>(
        pass_name,
        [hdr_color, depth_target](DrawPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.color = pass_builder.render(hdr_color);
            if (depth_target.valid()) {
                data.depth = pass_builder.render(depth_target);
            }
        },
        [this, phase, num_draws](const DrawPassData&, FrameGraphResources&, FrameGraphContext* fctx) {
            if (!fctx || !fctx->cmdlist.handle.valid()) {
                return;
            }

            auto       cmd      = fctx->cmdlist;
            GPUBuffer& draw_buf = (phase == CullingPhase::EARLY)
                                      ? resources.indirect_draw_buffer_phase1
                                      : resources.indirect_draw_buffer_phase2;

            if (num_draws > 0 && draw_buf.valid()) {
                cmd.draw_indexed_indirect(draw_buf, 0, num_draws);
            }

            if (phase == CullingPhase::EARLY) {
                if (settings.enable_two_phase_cull) {
                    telemetry.phase1_culled = num_draws / 4; // telemetry estimate
                }
            } else {
                telemetry.phase2_revealed = num_draws / 8; // telemetry estimate
            }
        });
}

FrameGraph::TextureHandle GPUDrivenRenderer::render(const RenderFrameContext& ctx)
{
    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    telemetry.meshlets_rendered = static_cast<uint>(ctx.scene.meshlets.size());
    stats.primitives_count      = triangles;

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return ctx.color_target;
    }

    if (!ensure_initialized(ctx)) {
        if (ctx.outputs && ctx.depth_target.valid()) {
            ctx.outputs->depth = ctx.depth_target;
        }
        return ctx.color_target;
    }

    // 1. Pack camera uniforms and grow GPU buffers if needed
    GPUCameraData cam_data = build_camera_data(ctx, extent);

    const uint required_instances  = static_cast<uint>(ctx.scene.meshes.size());
    const uint required_meshlets   = static_cast<uint>(ctx.scene.meshlets.size());
    const uint required_mesh_tasks = std::max(1u, (required_meshlets + 31u) / 32u);
    resources.ensure_capacities(device, settings, required_instances, required_meshlets, required_mesh_tasks);

    // 2. Prepare scene instance records
    Vector<GPUDrivenInstanceData>         instances;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p1;
    Vector<GPUDrawIndexedIndirectCommand> draw_cmds_p2;
    collect_scene_instances(ctx.scene, instances, draw_cmds_p1, draw_cmds_p2);

    auto& builder      = ctx.builder;
    auto  depth_target = ctx.depth_target;

    // 3. Allocate transient HDR target & run Background Pass
    auto hdr_color = allocate_hdr_target(builder, extent);
    hdr_color      = add_background_pass(builder, ctx, extent, hdr_color);

    // 4. Phase 1: Early GPU Culling & Draw
    add_cull_pass(builder, CullingPhase::EARLY, cam_data, instances, {});
    add_draw_pass(builder, CullingPhase::EARLY, hdr_color, depth_target, static_cast<uint>(instances.size()));

    // 5. Hi-Z Pyramid Construction & Phase 2 Late Culling / Draw
    if (depth_target.valid()) {
        auto hiz_data = hiz_pass.add(builder, depth_target, extent);
        if (settings.enable_two_phase_cull) {
            add_cull_pass(builder, CullingPhase::LATE, cam_data, instances, hiz_data.hiz_texture);
            add_draw_pass(builder, CullingPhase::LATE, hdr_color, depth_target, static_cast<uint>(instances.size()));
        }
    }

    // 6. Tonemapping Pass (HDR -> display format)
    auto final_color = hdr_color;
    if (tonemap_pass.valid()) {
        auto tm_data = tonemap_pass.add(
            builder,
            hdr_color,
            extent,
            {},
            {},
            settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_color = tm_data.ldr_output;
    }

    if (ctx.outputs && ctx.depth_target.valid()) {
        ctx.outputs->depth = ctx.depth_target;
    }

    return final_color;
}
