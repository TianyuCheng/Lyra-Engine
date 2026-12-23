#include <Lyra/Compiler.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>

#include "DeferredSettings.h"

using namespace lyra;

struct DeferredRendererInstance
{
    RendererDescriptor descriptor;
    DeferredSettings   settings;
    RendererStats      stats;

    GPUDevice device;
    Compiler  compiler;

    DeferredFeature             deferred_feature;
    GPUDrivenFeature            gpudriven_feature;
    ShadowMapPass               shadow_pass;
    SkyPass                     skybox_pass;
    MotionVectorPass            motion_vector_pass;
    TAAPass                     taa_pass;
    TonemappingPass             tonemap_pass;
    LightCullingPass            light_culling_pass;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    RenderFeatureSet            features;

    GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
    GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;

    bool is_initialized() const { return deferred_feature.valid(); }

    bool init(
        GPUDevice        in_device,
        Compiler         in_compiler,
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT)
    {
        if (is_initialized()) {
            if (cached_color_format == color_format && cached_depth_format == depth_format) {
                return true;
            }
            shutdown();
        }

        device              = in_device;
        compiler            = in_compiler;
        cached_color_format = color_format;
        cached_depth_format = depth_format;

        if (!RHI::api() || !compiler.handle.valid()) {
            return false;
        }

        SystemResources   sys_res  = descriptor.get_system_resources();
        RenderInitContext init_ctx = RenderInitContext::from(descriptor, sys_res);

        deferred_feature.set_system_resources(sys_res);
        deferred_feature.set_depth_format(depth_format);
        if (!deferred_feature.init(init_ctx)) {
            return false;
        }

        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
        shadow_pass.init(init_ctx, {.depth_format = cached_depth_format, .cache = geometry_bind_group_cache});
        skybox_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = cached_depth_format});
        motion_vector_pass.init(init_ctx, {.depth_format = cached_depth_format});
        taa_pass.init(init_ctx);
        if (sys_res.valid()) {
            tonemap_pass.init(init_ctx, {.output_format = cached_color_format});
        }
        light_culling_pass.init(init_ctx);

        if (auto res = features.init(init_ctx); !res) {
            spdlog::error("DeferredRenderer: failed to initialize render features: {}", res.error());
            return false;
        }

        gpudriven_feature.set_system_resources(sys_res);
        gpudriven_feature.set_formats(GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
        gpudriven_feature.set_output_mode(GPUDrivenOutputMode::GBUFFER);
        gpudriven_feature.enabled = settings.use_gpu_driven;
        if (settings.use_gpu_driven && !gpudriven_feature.init(init_ctx)) {
            spdlog::error("DeferredRenderer: failed to initialize GPUDrivenFeature");
            return false;
        }

        return deferred_feature.valid();
    }

    void shutdown()
    {
        if (!is_initialized()) {
            return;
        }

        device.wait();

        features.shutdown();
        gpudriven_feature.shutdown();
        deferred_feature.shutdown();
        shadow_pass.destroy();
        skybox_pass.destroy();
        motion_vector_pass.destroy();
        taa_pass.destroy();
        tonemap_pass.destroy();
        light_culling_pass.destroy();
        if (geometry_bind_group_cache) {
            geometry_bind_group_cache->destroy();
            geometry_bind_group_cache.reset();
        }
    }
};

static CString get_name()
{
    return "Deferred Renderer";
}

static RendererRequirements get_requirements()
{
    return {};
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererCapabilityFlag::RASTERIZATION |
                                  RendererCapabilityFlag::COMPUTE_CULLING |
                                  RendererCapabilityFlag::MESH_SHADERS |
                                  RendererCapabilityFlag::HARDWARE_RAYTRACING |
                                  RendererCapabilityFlag::POST_PROCESSING |
                                  RendererCapabilityFlag::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH |
                                  PrimitiveSupport::MESHLET |
                                  PrimitiveSupport::BVH;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto instance        = std::make_unique<DeferredRendererInstance>();
    instance->descriptor = descriptor;
    instance->device     = descriptor.device;
    instance->compiler   = descriptor.compiler;

    if (RHI::api() && descriptor.compiler.handle.valid()) {
        if (!instance->init(descriptor.device, descriptor.compiler, descriptor.color_format, descriptor.depth_format)) {
            return false;
        }
    }

    out_handle = RendererHandle(instance.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->shutdown();
        delete ptr;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->descriptor.initial_extent = {width, height};
        ptr->taa_pass.reset_history();
        if (ptr->gpudriven_feature.valid()) {
            ptr->gpudriven_feature.resize(width, height);
        }
        ptr->features.resize(width, height);
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->settings.from_toml(config);
        bool gpu_cfg_ok = true;
        if (auto features_tbl = config["features"].as_table()) {
            if (auto gpu_tbl = (*features_tbl)["GPUDriven"].as_table()) {
                gpu_cfg_ok = ptr->gpudriven_feature.configure(*gpu_tbl);
            }
        } else {
            gpu_cfg_ok = ptr->gpudriven_feature.configure(config);
        }
        if (!gpu_cfg_ok) {
            spdlog::error("DeferredRenderer::configure failed for GPUDrivenFeature");
            return false;
        }
        if (auto res = ptr->features.configure(config); !res) {
            spdlog::error("DeferredRenderer::configure failed: {}", res.error());
            return false;
        }
        return true;
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        TOML out = ptr->settings.to_toml();
        ptr->features.serialize(out);
        if (ptr->settings.use_gpu_driven || ptr->gpudriven_feature.valid()) {
            TOML features_tbl;
            if (auto existing = out["features"].as_table()) {
                features_tbl = *existing;
            }
            features_tbl.insert_or_assign("GPUDriven", ptr->gpudriven_feature.serialize());
            out.insert_or_assign("features", std::move(features_tbl));
        }
        return out;
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->settings.draw_inspector();
        if (ptr->settings.use_gpu_driven) {
            ptr->gpudriven_feature.inspect();
        }
        ptr->features.inspect();
        ui::section("Telemetry", LYRA_ICON_INFO, [&]() {
            ui::properties([&]() {
                ui::integer("Draw Calls", (int&)ptr->stats.draw_calls);
                ui::integer("Primitives Rendered", (int&)ptr->stats.primitives_count);
            });
        });
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        out_stats = ptr->stats;
    }
}

static RenderFrameOutputs build_frame(
    RendererHandle            handle,
    const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<DeferredRendererInstance>();
    if (!renderer || !ctx.color_target.valid()) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    if (!renderer->is_initialized() && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = renderer->compiler.handle.valid() ? renderer->compiler : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            renderer->init(dev, comp, ctx.color_format, ctx.depth_format);
        }
    }

    if (!renderer->is_initialized()) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    RenderView view    = ctx.view;
    view.render_extent = extent;

    // 0. Shadow mapping pass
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
    if (renderer->settings.shadow.enabled && (!ctx.scene.directional_lights.empty() || has_local_shadows) && renderer->shadow_pass.valid()) {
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
        auto s_data = renderer->shadow_pass.add(
            ctx.builder, view, ctx.scene, 1, 2048, 1024, shadow_vis.mesh_indices, has_shadow_vis);
        shadow_map_h   = s_data.shadow_map_array;
        spot_shadow_h  = s_data.spot_shadow_maps;
        point_shadow_h = s_data.point_shadow_cubes;
    }

    // 1. Clustered light culling pass
    GPUBufferSlice in_lights = ctx.scene_lighting ? ctx.scene_lighting->lights_slice : GPUBufferSlice{};
    auto           culling   = renderer->light_culling_pass.add(ctx.builder, view, ctx.scene, in_lights);
    GPUBufferSlice l_slice   = in_lights.valid() ? in_lights : renderer->light_culling_pass.get_lights_slice();

    RenderFrameData    frame_data{};
    RenderFrameContext exec_ctx = renderer->features.prepare_context(ctx, frame_data);

    if (shadow_map_h.valid() || spot_shadow_h.valid() || point_shadow_h.valid()) {
        exec_ctx.publish<ShadowTargets>(ShadowTargets{
            .shadow_map_array   = shadow_map_h,
            .spot_shadow_maps   = spot_shadow_h,
            .point_shadow_cubes = point_shadow_h,
            .light_view_proj    = renderer->shadow_pass.get_light_view_proj(),
            .spot_shadows_slice = renderer->shadow_pass.get_spot_shadows_slice(),
            .spot_array_view    = renderer->shadow_pass.get_spot_array_view(),
            .point_cube_view    = renderer->shadow_pass.get_point_cube_view(),
            .shadow_pass        = &renderer->shadow_pass,
        });
    }

    exec_ctx.publish<LightCullingTargets>(LightCullingTargets{
        .cluster_grid_buffer = culling.cluster_grid_buffer,
        .light_index_list    = culling.light_index_list,
        .stats_buffer        = culling.stats_buffer,
        .lights_slice        = l_slice,
        .froxel              = culling.froxel,
        .cluster_grid_x      = culling.cluster_grid_x,
        .cluster_grid_y      = culling.cluster_grid_y,
        .cluster_grid_z      = culling.cluster_grid_z,
        .num_lights          = ctx.scene_lighting ? ctx.scene_lighting->total_light_count
                                                  : static_cast<uint>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size()),
    });

    // 2. G-Buffer (via GPUDrivenFeature when enabled, or classic GBufferPass) + Deferred Lighting
    if (renderer->settings.use_gpu_driven) {
        if (!renderer->gpudriven_feature.valid()) {
            SystemResources   sys_res  = renderer->descriptor.get_system_resources();
            RenderInitContext init_ctx = RenderInitContext::from(renderer->descriptor, sys_res);
            renderer->gpudriven_feature.set_system_resources(sys_res);
            renderer->gpudriven_feature.set_formats(GPUTextureFormat::RGBA16FLOAT, renderer->cached_depth_format);
            renderer->gpudriven_feature.set_output_mode(GPUDrivenOutputMode::GBUFFER);
            renderer->gpudriven_feature.init(init_ctx);
        }

        auto depth_h = ctx.depth_target;
        if (!depth_h.valid()) {
            struct DeferredDepthAllocData
            {
                FrameGraphHandle<FrameGraphTexture> depth;
            };
            auto alloc_data = ctx.builder.add_pass<DeferredDepthAllocData>(
                "DeferredDepthAllocPass",
                [&](DeferredDepthAllocData& data, FrameGraphPassBuilder& pass_builder) {
                    auto depth_desc   = GPUTextureDescriptor{};
                    depth_desc.label  = "deferred_depth_buffer";
                    depth_desc.size   = {extent.width, extent.height, 1};
                    depth_desc.format = renderer->cached_depth_format;
                    depth_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                    data.depth        = pass_builder.create<FrameGraphTexture>(depth_desc);
                },
                [](const DeferredDepthAllocData&, FrameGraphResources&, FrameGraphContext*) {
                });
            depth_h = alloc_data.depth;
        }

        if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
            targets->depth = depth_h;
        }
        renderer->gpudriven_feature.enabled = true;
        renderer->gpudriven_feature.execute(exec_ctx);
    }

    renderer->deferred_feature.execute(exec_ctx);

    FrameGraphHandle<FrameGraphTexture> hdr_color{};
    FrameGraphHandle<FrameGraphTexture> depth_tex{};
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        hdr_color = targets->color;
        depth_tex = targets->depth;
    }

    // 3. Background pass (fills sky/clear color where depth >= 1.0)
    if (renderer->settings.background.mode != BackgroundMode::SOLID_COLOR && renderer->skybox_pass.valid()) {
        SkyPassParams sky_params{};
        sky_params.color_target  = hdr_color;
        sky_params.depth_target  = depth_tex;
        sky_params.mode          = (renderer->settings.background.mode == BackgroundMode::CUBEMAP) ? SkyMode::CUBEMAP : SkyMode::ATMOSPHERE;
        sky_params.exposure      = renderer->settings.background.sky_exposure;
        sky_params.rotation      = renderer->settings.background.sky_rotation;
        sky_params.depth_load_op = GPULoadOp::LOAD;
        sky_params.color_load_op = GPULoadOp::LOAD;

        auto sky_data = renderer->skybox_pass.add(ctx.builder, view, ctx.scene, sky_params);
        hdr_color     = sky_data.color_output;
    }

    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = hdr_color;
        targets->depth = depth_tex;
    }

    exec_ctx.invoke<RenderEvent::OPAQUE_POST>();
    exec_ctx.invoke<RenderEvent::TRANSPARENT>();
    exec_ctx.invoke<RenderEvent::UPSCALE>();
    exec_ctx.invoke<RenderEvent::POST_PROCESS>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        hdr_color = targets->color;
    }

    if (renderer->settings.taa.enabled && renderer->motion_vector_pass.valid() && renderer->taa_pass.valid() && depth_tex.valid()) {
        const CullResult* vis = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<CullResult>() : nullptr;
        if (!vis && exec_ctx.render_world && exec_ctx.frame_arena) {
            vis = exec_ctx.publish<CullResult>(exec_ctx.cull().frustum(view).execute(exec_ctx.frame_arena));
        }
        auto mv_data = renderer->motion_vector_pass.add(
            ctx.builder,
            view,
            ctx.scene,
            depth_tex,
            extent,
            vis ? vis->mesh_indices : View<uint>{},
            vis != nullptr);
        auto taa_data = renderer->taa_pass.add(ctx.builder, hdr_color, depth_tex, mv_data.motion_vectors, extent, renderer->settings.taa);
        hdr_color     = taa_data.color_output;
    }

    auto final_color = hdr_color;
    if (renderer->tonemap_pass.valid()) {
        FrameGraphHandle<FrameGraphTexture> exposure_h{};
        if (exec_ctx.frame_data) {
            if (auto exp = exec_ctx.frame_data->try_get<AutoExposureTarget>()) {
                exposure_h = exp->exposure_data;
            }
        }
        auto tm_data = renderer->tonemap_pass.add(
            ctx.builder,
            hdr_color,
            extent,
            exposure_h,
            renderer->settings.tonemapping,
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

    if (renderer->settings.use_gpu_driven) {
        renderer->gpudriven_feature.get_statistics(renderer->stats);
    } else {
        renderer->stats.draw_calls       = renderer->deferred_feature.draw_calls;
        renderer->stats.primitives_count = renderer->deferred_feature.primitives_count;
    }

    return RenderFrameOutputs{
        .color = final_color,
        .depth = depth_tex,
    };
}

namespace lyra::deferred
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    RendererAPI create()
    {
        RendererAPI api{};
        api.get_name         = get_name;
        api.get_requirements = get_requirements;
        api.get_capabilities = get_capabilities;
        api.create_renderer  = create_renderer;
        api.delete_renderer  = delete_renderer;
        api.resize           = resize;
        api.configure        = configure;
        api.serialize        = serialize;
        api.inspect          = inspect;
        api.get_statistics   = get_statistics;
        api.build_frame      = build_frame;
        return api;
    }
} // namespace lyra::deferred
