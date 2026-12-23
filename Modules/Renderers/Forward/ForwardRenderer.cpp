#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>

#include "ForwardRenderer.h"

using namespace lyra;

bool ForwardRenderer::init(
    GPUDevice                   in_device,
    Compiler                    in_compiler,
    const SystemTextures*       system_textures,
    GPUTextureFormat            in_color_format,
    GPUTextureFormat            in_depth_format,
    ShaderCache*                shader_cache,
    FileLoader*                 file_loader,
    const SystemSamplers*       system_samplers,
    const MaterialTextureTable* material_textures)
{
    if (is_initialized()) {
        if (cached_color_format == in_color_format && cached_depth_format == in_depth_format) {
            return true;
        }
        shutdown();
    }

    device                   = in_device;
    compiler                 = in_compiler;
    cached_system_textures   = system_textures;
    cached_system_samplers   = system_samplers;
    cached_material_textures = material_textures;
    cached_shader_cache      = shader_cache;
    cached_file_loader       = file_loader;
    cached_color_format      = in_color_format;
    cached_depth_format      = in_depth_format;

    if (!RHI::api() || !compiler.handle.valid()) {
        return false;
    }

    geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();

    SystemResources   sys_res{system_textures, system_samplers, material_textures};
    RenderInitContext init_ctx{
        .device           = device,
        .compiler         = compiler,
        .system_resources = &sys_res,
        .shader_cache     = shader_cache,
        .file_loader      = file_loader,
    };

    // 1. initialize reusable ForwardFeature (linear HDR intermediate target + optional depth prepass)
    forward_feature.set_system_resources(sys_res);
    forward_feature.set_geometry_cache(geometry_bind_group_cache);
    forward_feature.set_depth_format(cached_depth_format);
    if (!forward_feature.init(init_ctx)) {
        return false;
    }

    // 3. initialize shadow pass
    shadow_pass.init(init_ctx, {.depth_format = cached_depth_format, .cache = geometry_bind_group_cache});

    // 4. initialize light culling pass for Forward+
    light_culling_pass.init(init_ctx);

    // 5. initialize atmospheric/cubemap skybox pass (linear HDR)
    skybox_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = cached_depth_format});

    // 6. initialize motion vectors, TAA, and tonemapping pass (HDR -> display format)
    motion_vector_pass.init(init_ctx, {.depth_format = cached_depth_format});
    taa_pass.init(init_ctx);
    if (system_textures && system_samplers) {
        tonemap_pass.init(init_ctx, {.output_format = cached_color_format});
    }

    // 7. initialize pluggable feature set
    features.add_feature<FogFeature>()->enabled = false;
    if (auto res = features.init(init_ctx); !res) {
        spdlog::error("ForwardRenderer: failed to initialize render features: {}", res.error());
        return false;
    }

    // 8. optionally initialize GPU-Driven opaque execution strategy
    gpudriven_feature.set_system_resources(sys_res);
    gpudriven_feature.set_formats(GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
    gpudriven_feature.enabled = settings.use_gpu_driven;
    if (settings.use_gpu_driven && !gpudriven_feature.init(init_ctx)) {
        spdlog::error("ForwardRenderer: failed to initialize GPUDrivenFeature");
        return false;
    }

    return forward_feature.valid();
}

void ForwardRenderer::shutdown()
{
    if (is_initialized()) {
        features.shutdown();
        gpudriven_feature.shutdown();
        forward_feature.shutdown();
        shadow_pass.destroy();
        light_culling_pass.destroy();
        skybox_pass.destroy();
        motion_vector_pass.destroy();
        taa_pass.destroy();
        tonemap_pass.destroy();
        if (geometry_bind_group_cache) {
            geometry_bind_group_cache->destroy();
            geometry_bind_group_cache.reset();
        }
    }
}

void ForwardRenderer::resize(uint width, uint height)
{
    taa_pass.reset_history();
    if (gpudriven_feature.valid()) {
        gpudriven_feature.resize(width, height);
    }
    features.resize(width, height);
}

RenderFrameOutputs ForwardRenderer::render(const RenderFrameContext& ctx)
{
    if (!ctx.color_target.valid()) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (extent.width == 0 || extent.height == 0) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    // lazy-init if created without active RHI or if depth format changed.
    // Note: TonemappingPass handles color_format changes internally without tearing down the renderer.
    if ((!is_initialized() || cached_depth_format != ctx.depth_format) && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = compiler.handle.valid() ? compiler : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            const SystemTextures*       sys_tex  = cached_system_textures
                                                       ? cached_system_textures
                                                       : (ctx.services ? ctx.services->try_get<SystemTextures*>() : nullptr);
            const SystemSamplers*       sys_smp  = cached_system_samplers
                                                       ? cached_system_samplers
                                                       : (ctx.services ? ctx.services->try_get<SystemSamplers*>() : nullptr);
            const MaterialTextureTable* mat_tex  = cached_material_textures
                                                       ? cached_material_textures
                                                       : (ctx.services ? ctx.services->try_get<MaterialTextureTable*>() : nullptr);
            ShaderCache*                s_cache  = cached_shader_cache
                                                       ? cached_shader_cache
                                                       : (ctx.services ? ctx.services->try_get<ShaderCache*>() : nullptr);
            FileLoader*                 f_loader = cached_file_loader
                                                       ? cached_file_loader
                                                       : (ctx.services ? ctx.services->try_get<FileLoader*>() : nullptr);
            init(dev, comp, sys_tex, ctx.color_format, ctx.depth_format, s_cache, f_loader, sys_smp, mat_tex);
        }
    } else if (cached_color_format != ctx.color_format) {
        cached_color_format = ctx.color_format;
    }

    if (!is_initialized()) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    RenderView view    = ctx.view;
    view.render_extent = extent;

    auto& builder = ctx.builder;

    // ensure depth target handle is valid
    auto depth_h           = ctx.depth_target;
    bool needs_depth_clear = true;
    if (!depth_h.valid()) {
        struct DepthAllocPassData
        {
            FrameGraphHandle<FrameGraphTexture> depth;
        };
        auto alloc_data = builder.add_pass<DepthAllocPassData>(
            "DepthAllocPass",
            [&](DepthAllocPassData& data, FrameGraphPassBuilder& pass_builder) {
                auto depth_desc   = GPUTextureDescriptor{};
                depth_desc.label  = "forward_depth_buffer";
                depth_desc.size   = {extent.width, extent.height, 1};
                depth_desc.format = ctx.depth_format;
                depth_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.depth        = pass_builder.create<FrameGraphTexture>(depth_desc);
            },
            [](const DepthAllocPassData&, FrameGraphResources&, FrameGraphContext*) {
            });
        depth_h           = alloc_data.depth;
        needs_depth_clear = true;
    }

    // 1. Shadow mapping pass (if shadows enabled and any directional/spot/point light casts shadows)
    FrameGraphHandle<FrameGraphTexture> shadow_map_h{};
    FrameGraphHandle<FrameGraphTexture> spot_shadow_h{};
    FrameGraphHandle<FrameGraphTexture> point_shadow_h{};
    bool                                has_local_shadows = false;
    for (const auto& ll : ctx.scene.local_lights) {
        if (ll.cast_shadows && ll.range > 0.0f) {
            has_local_shadows = true;
            break;
        }
    }
    if (settings.shadow.enabled && (!ctx.scene.directional_lights.empty() || has_local_shadows) && shadow_pass.valid()) {
        CullResult shadow_vis{};
        const bool has_shadow_vis = (ctx.render_world && ctx.frame_arena);
        if (has_shadow_vis) {
            const float shadow_radius = view.far_plane > 0.0f ? view.far_plane : 100.0f;
            shadow_vis                = ctx.cull()
                                            .sphere(view.camera_position, shadow_radius)
                                            .primitives(CullPrimitiveType::MESH)
                                            .shadows_only()
                                            .execute(ctx.frame_arena);
        }
        auto s_data = shadow_pass.add(
            builder, view, ctx.scene, 1, 2048, 1024, shadow_vis.mesh_indices, has_shadow_vis);
        shadow_map_h   = s_data.shadow_map_array;
        spot_shadow_h  = s_data.spot_shadow_maps;
        point_shadow_h = s_data.point_shadow_cubes;
    }

    // 2. Allocate transient linear HDR scene color target and prepare per-frame Services & RenderEvent context
    struct HDRAllocPassData
    {
        FrameGraphHandle<FrameGraphTexture> color;
    };
    auto hdr_alloc = builder.add_pass<HDRAllocPassData>(
        "ForwardHDRAllocPass",
        [&](HDRAllocPassData& data, FrameGraphPassBuilder& pass_builder) {
            auto hdr_desc   = GPUTextureDescriptor{};
            hdr_desc.label  = "forward_hdr_color";
            hdr_desc.size   = {extent.width, extent.height, 1};
            hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
            hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::STORAGE_BINDING;
            data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
        },
        [](const HDRAllocPassData&, FrameGraphResources&, FrameGraphContext*) {
        });

    RenderFrameData    frame_data{};
    RenderFrameContext exec_ctx = features.prepare_context(ctx, frame_data);
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = hdr_alloc.color;
        targets->depth = depth_h;
    }
    exec_ctx.publish<BackgroundState>(BackgroundState{
        .needs_color_clear = true,
        .needs_depth_clear = true,
    });

    // 3. Depth Prepass via ForwardFeature (when in depth debug mode, skipped for GPU-driven path)
    if (!settings.use_gpu_driven) {
        forward_feature.enable_depth_prepass = (settings.debug_mode == 5);
        forward_feature.execute_depth_prepass(exec_ctx);
        if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
            depth_h = targets->depth;
        }
        if (auto bg_state = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<BackgroundState>() : nullptr) {
            needs_depth_clear = bg_state->needs_depth_clear;
        }
    }

    // 4. Clustered Light Culling (Forward+)
    LightCullingData culling_data{};
    GPUBufferSlice   lights_slice{};
    if (ctx.scene_lighting && ctx.scene_lighting->valid()) {
        lights_slice = ctx.scene_lighting->lights_slice;
    }
    if (light_culling_pass.valid()) {
        culling_data = light_culling_pass.add(builder, view, ctx.scene, lights_slice);
        if (!lights_slice.valid()) {
            lights_slice = light_culling_pass.get_lights_slice();
        }
    }
    exec_ctx.publish<LightCullingTargets>(LightCullingTargets{
        .cluster_grid_buffer = culling_data.cluster_grid_buffer,
        .light_index_list    = culling_data.light_index_list,
        .stats_buffer        = culling_data.stats_buffer,
        .lights_slice        = lights_slice,
        .froxel              = culling_data.froxel,
        .cluster_grid_x      = culling_data.cluster_grid_x,
        .cluster_grid_y      = culling_data.cluster_grid_y,
        .cluster_grid_z      = culling_data.cluster_grid_z,
        .num_lights          = ctx.scene_lighting ? ctx.scene_lighting->total_light_count
                                                  : static_cast<uint>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size()),
    });

    if (shadow_map_h.valid() || spot_shadow_h.valid() || point_shadow_h.valid()) {
        exec_ctx.publish<ShadowTargets>(ShadowTargets{
            .shadow_map_array   = shadow_map_h,
            .spot_shadow_maps   = spot_shadow_h,
            .point_shadow_cubes = point_shadow_h,
            .light_view_proj    = shadow_pass.get_light_view_proj(),
            .spot_shadows_slice = shadow_pass.get_spot_shadows_slice(),
            .spot_array_view    = shadow_pass.get_spot_array_view(),
            .point_cube_view    = shadow_pass.get_point_cube_view(),
            .shadow_pass        = &shadow_pass,
        });
    }

    // 5. Background Pass
    auto current_color     = hdr_alloc.color;
    bool needs_color_clear = true;
    if (settings.background.mode == BackgroundMode::SOLID_COLOR) {
        const auto& cc         = settings.background.clear_color;
        auto        clear_data = ClearPass::add(
            builder,
            current_color,
            needs_depth_clear ? depth_h : FrameGraphHandle<FrameGraphTexture>{},
            extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w},
            1.0f);
        current_color     = clear_data.color;
        needs_depth_clear = false;
        needs_color_clear = false;
    } else if (skybox_pass.valid()) {
        SkyPassParams sky_params{};
        sky_params.color_target  = current_color;
        sky_params.depth_target  = depth_h;
        sky_params.mode          = (settings.background.mode == BackgroundMode::CUBEMAP) ? SkyMode::CUBEMAP : SkyMode::ATMOSPHERE;
        sky_params.exposure      = settings.background.sky_exposure;
        sky_params.rotation      = settings.background.sky_rotation;
        sky_params.depth_load_op = needs_depth_clear ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
        sky_params.color_load_op = needs_color_clear ? GPULoadOp::CLEAR : GPULoadOp::LOAD;

        auto sky_data     = skybox_pass.add(builder, view, ctx.scene, sky_params);
        current_color     = sky_data.color_output;
        needs_depth_clear = false;
        needs_color_clear = false;
    }

    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = current_color;
        targets->depth = depth_h;
    }
    exec_ctx.publish<BackgroundState>(BackgroundState{
        .needs_color_clear = needs_color_clear,
        .needs_depth_clear = needs_depth_clear,
    });

    // 6. Opaque Base Pass (Classic Forward+ or GPU-Driven Execution Strategy)
    if (settings.use_gpu_driven) {
        if (!gpudriven_feature.valid()) {
            SystemResources   sys_res{cached_system_textures, cached_system_samplers, cached_material_textures};
            RenderInitContext init_ctx{
                .device           = device,
                .compiler         = compiler,
                .system_resources = &sys_res,
                .shader_cache     = cached_shader_cache,
                .file_loader      = cached_file_loader,
            };
            gpudriven_feature.set_system_resources(sys_res);
            gpudriven_feature.set_formats(GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
            gpudriven_feature.init(init_ctx);
        }
        gpudriven_feature.enabled = true;
        gpudriven_feature.execute(exec_ctx);
    } else {
        forward_feature.execute_opaque(exec_ctx);
    }
    auto hdr_resolved = current_color;
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        hdr_resolved = targets->color;
        depth_h      = targets->depth;
    }

    if (!ctx.scene.gaussian_splats.empty()) {
        features.ensure_feature<GaussianSplatFeature>("GaussianSplatting");
    }

    exec_ctx.invoke<RenderEvent::OPAQUE_POST>();
    exec_ctx.invoke<RenderEvent::TRANSPARENT>();
    exec_ctx.invoke<RenderEvent::UPSCALE>();
    exec_ctx.invoke<RenderEvent::POST_PROCESS>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        hdr_resolved = targets->color;
    }

    // 6. Tonemapping Pass (HDR -> LDR ctx.color_target)
    auto final_color = hdr_resolved;
    if (tonemap_pass.valid()) {
        FrameGraphHandle<FrameGraphTexture> exposure_h{};
        if (exec_ctx.frame_data) {
            if (auto exp = exec_ctx.frame_data->try_get<AutoExposureTarget>()) {
                exposure_h = exp->exposure_data;
            }
        }
        auto tm_data = tonemap_pass.add(
            builder,
            hdr_resolved,
            extent,
            exposure_h,
            settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_color = tm_data.ldr_output;
    }

    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = final_color;
    }
    exec_ctx.invoke<RenderEvent::OVERLAY>();
    exec_ctx.invoke<RenderEvent::FRAME_POST>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        final_color = targets->color;
    }

    // 7. Update telemetry stats
    if (settings.use_gpu_driven) {
        gpudriven_feature.get_statistics(stats);
    } else {
        stats.draw_calls       = forward_feature.draw_calls;
        stats.primitives_count = forward_feature.primitives_count;
    }

    return RenderFrameOutputs{
        .color = final_color,
        .depth = depth_h,
    };
}

void ForwardRenderer::draw_inspector()
{
    settings.draw_inspector();
    if (settings.use_gpu_driven) {
        gpudriven_feature.inspect();
    }
    features.inspect();
    ui::section("Telemetry", LYRA_ICON_INFO, [&]() {
        ui::properties([&]() {
            ui::integer("Draw Calls", (int&)stats.draw_calls);
            ui::integer("Primitives Rendered", (int&)stats.primitives_count);
        });
    });
}
