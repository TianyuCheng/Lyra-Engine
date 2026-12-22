
#include <Lyra/Graphics.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

static CString get_name()
{
    return "PathTracer";
}

static RendererRequirements get_requirements()
{
    return path_tracer_requirements();
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererCapabilityFlag::HARDWARE_RAYTRACING |
                                  RendererCapabilityFlag::ACCUMULATION |
                                  RendererCapabilityFlag::POST_PROCESSING |
                                  RendererCapabilityFlag::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::BVH |
                                  PrimitiveSupport::MESH;
    caps.max_directional_lights = 16;
    caps.max_local_lights       = 4096;
    caps.supports_hdr           = true;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto instance        = std::make_unique<PathTracerRenderer>();
    instance->descriptor = descriptor;
    instance->device     = descriptor.device;
    instance->compiler   = descriptor.compiler;

    if (RHI::api() && descriptor.compiler.handle.valid() && descriptor.device.valid()) {
        SystemResources   sys_res  = descriptor.get_system_resources();
        RenderInitContext init_ctx = RenderInitContext::from(descriptor, sys_res);
        if (!instance->init(init_ctx)) {
            instance->cleanup();
            return false;
        }
        if (auto res = instance->features.init(init_ctx); !res) {
            spdlog::error("PathTracerRenderer: failed to initialize render features: {}", res.error());
            return false;
        }
    }

    out_handle = RendererHandle(instance.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->features.shutdown();
        ptr->cleanup();
        delete ptr;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        if (ptr->accumulation_extent.width != width || ptr->accumulation_extent.height != height) {
            ptr->descriptor.initial_extent = {width, height};
            if (ptr->accumulation_view.valid()) ptr->accumulation_view.destroy();
            if (ptr->accumulation_tex.valid()) ptr->accumulation_tex.destroy();
            ptr->accumulation_extent = {0, 0};
            ptr->destroy_restir_resources();
            ptr->accumulated_frames = 0;
            ptr->features.resize(width, height);
        }
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->settings.from_toml(config);
        if (auto res = ptr->features.configure(config); !res) {
            spdlog::error("PathTracerRenderer::configure failed: {}", res.error());
            return false;
        }
        ptr->accumulated_frames = 0;
        return true;
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        TOML out = ptr->settings.to_toml();
        ptr->features.serialize(out);
        return out;
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->settings.draw_inspector();
        ptr->features.inspect();
        ui::section("Telemetry", LYRA_ICON_INFO, [&]() {
            ui::properties([&]() {
                ui::integer("Primitives Rendered", (int&)ptr->stats.primitives_count);
                ui::integer("Dispatch Calls", (int&)ptr->stats.dispatch_calls);
                ui::integer("Accumulated Frames", (int&)ptr->accumulated_frames);
                ui::integer("Rays Traced", (int&)ptr->rays_traced);
            });
        });
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        out_stats = ptr->stats;
    }
}

static RenderFrameOutputs build_frame(RendererHandle handle, const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<PathTracerRenderer>();
    if (!renderer) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return {.color = ctx.color_target, .depth = ctx.depth_target};
    }

    // reset temporal accumulation if camera moved
    Matrix4x4 cur_view_proj = ctx.view.projection * ctx.view.view;
    if (cur_view_proj != renderer->prev_view_proj || renderer->scene_revision != ctx.scene.ray_tracing_revision) {
        renderer->scene_revision             = ctx.scene.ray_tracing_revision;
        renderer->radiance_cache_needs_clear = true;
        renderer->restir_direct_init = renderer->restir_gi_init = renderer->restir_pt_init = false;
        renderer->accumulated_frames                                                       = 0;
        renderer->prev_view_proj                                                           = cur_view_proj;
    }

    // lazy initialization if needed (or if output color format changed)
    if ((!renderer->path_trace_pipeline.valid()) ||
        renderer->cached_color_format != ctx.color_format) {
        auto comp = renderer->compiler.handle.valid()
                        ? renderer->compiler
                        : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            renderer->cached_color_format = ctx.color_format;
            SystemResources   sys_res     = renderer->descriptor.get_system_resources();
            RenderInitContext init_ctx{
                .device           = renderer->device,
                .compiler         = comp,
                .system_resources = &sys_res,
                .shader_cache     = renderer->descriptor.shader_cache,
                .file_loader      = renderer->descriptor.file_loader,
            };
            if (!renderer->path_trace_pipeline.valid()) {
                renderer->init(init_ctx);
            } else {
                if (sys_res.valid()) {
                    renderer->tonemap_pass.init(init_ctx, {.output_format = renderer->cached_color_format});
                }
            }
        }
    }

    renderer->ensure_accumulation_texture(extent);

    // resolve active tlas
    GPUTlasHandle active_tlas = ctx.scene.scene_tlas;
    if (!ctx.scene.has_ray_tracing_scene()) {
        renderer->accumulated_frames = 0;
        const auto cc                = renderer->settings.background.clear_color;
        auto       cleared           = ClearPass::add(ctx.builder, ctx.color_target, ctx.depth_target, extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w}, 1.0f);
        return {.color = cleared.color, .depth = cleared.depth};
    }

    bool use_denoiser = renderer->settings.enable_denoiser &&
                        renderer->settings.denoiser_iterations > 0 &&
                        renderer->atrous_pipeline.valid();

    bool use_restir_pt = renderer->settings.enable_restir_pt &&
                         renderer->restir_pt_initial_pipeline.valid() &&
                         renderer->restir_pt_temporal_pipeline.valid() &&
                         renderer->restir_pt_spatial_pipeline.valid();

    bool use_restir_di = !use_restir_pt &&
                         renderer->settings.enable_restir_di &&
                         renderer->restir_initial_pipeline.valid() &&
                         renderer->restir_temporal_pipeline.valid() &&
                         renderer->restir_spatial_pipeline.valid();

    bool use_restir_gi = !use_restir_pt &&
                         renderer->settings.enable_restir_gi &&
                         renderer->restir_gi_initial_pipeline.valid() &&
                         renderer->restir_gi_temporal_pipeline.valid() &&
                         renderer->restir_gi_spatial_pipeline.valid();

    bool use_radiance_cache = renderer->settings.enable_radiance_cache &&
                              renderer->radiance_cache_pipeline.valid();

    renderer->ensure_restir_resources(extent, use_restir_di, use_restir_gi, use_restir_pt);
    renderer->ensure_radiance_cache_resources(use_radiance_cache);

    if (use_restir_pt) {
        renderer->add_restir_pt_pass(ctx, extent, active_tlas, use_radiance_cache);
    } else {
        if (use_restir_di) {
            renderer->add_restir_di_pass(ctx, extent, active_tlas);
        }
        if (use_restir_gi) {
            renderer->add_restir_gi_pass(ctx, extent, active_tlas, use_restir_di);
        }
    }

    // Render primary background via ClearPass or SkyPass into a reusable HDR texture
    struct PathTracerBGAllocData
    {
        FrameGraphHandle<FrameGraphTexture> color;
        FrameGraphHandle<FrameGraphTexture> depth;
    };
    auto bg_alloc = ctx.builder.add_pass<PathTracerBGAllocData>(
        "PathTracerBGAllocPass",
        [&](PathTracerBGAllocData& data, FrameGraphPassBuilder& pass_builder) {
            auto bg_desc   = GPUTextureDescriptor{};
            bg_desc.label  = "path_tracer_bg_hdr";
            bg_desc.size   = {extent.width, extent.height, 1};
            bg_desc.format = GPUTextureFormat::RGBA16FLOAT;
            bg_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.color     = pass_builder.create<FrameGraphTexture>(bg_desc);

            if (!ctx.depth_target.valid()) {
                auto depth_desc   = GPUTextureDescriptor{};
                depth_desc.label  = "path_tracer_bg_depth";
                depth_desc.size   = {extent.width, extent.height, 1};
                depth_desc.format = ctx.depth_format;
                depth_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.depth        = pass_builder.create<FrameGraphTexture>(depth_desc);
            }
        },
        [](const PathTracerBGAllocData&, FrameGraphResources&, FrameGraphContext*) {
        });

    auto bg_color = bg_alloc.color;
    auto bg_depth = ctx.depth_target.valid() ? ctx.depth_target : bg_alloc.depth;
    if (renderer->settings.background.mode == BackgroundMode::SOLID_COLOR || !renderer->skybox_pass.valid()) {
        const auto& cc         = renderer->settings.background.clear_color;
        auto        clear_data = ClearPass::add(
            ctx.builder,
            bg_color,
            bg_depth,
            extent,
            GPUColor{cc.x, cc.y, cc.z, cc.w},
            1.0f);
        bg_color = clear_data.color;
    } else {
        SkyPassParams sky_params{};
        sky_params.color_target  = bg_color;
        sky_params.depth_target  = bg_depth;
        sky_params.mode          = (renderer->settings.background.mode == BackgroundMode::CUBEMAP) ? SkyMode::CUBEMAP : SkyMode::ATMOSPHERE;
        sky_params.exposure      = renderer->settings.background.sky_exposure;
        sky_params.rotation      = renderer->settings.background.sky_rotation;
        sky_params.depth_load_op = GPULoadOp::CLEAR;
        sky_params.color_load_op = GPULoadOp::CLEAR;

        auto sky_data = renderer->skybox_pass.add(ctx.builder, ctx.view, ctx.scene, sky_params);
        bg_color      = sky_data.color_output;
    }

    GPUTextureDescriptor raw_desc{};
    raw_desc.label           = "path_tracer_raw";
    raw_desc.dimension       = GPUTextureDimension::x2D;
    raw_desc.size            = GPUExtent3D{extent.width, extent.height, 1};
    raw_desc.format          = GPUTextureFormat::RGBA16FLOAT;
    raw_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
    raw_desc.mip_level_count = 1;

    FrameGraphHandle<FrameGraphTexture> final_output = renderer->add_path_tracer_pass(ctx, extent, active_tlas, use_denoiser, use_restir_di, use_restir_gi, use_restir_pt, use_radiance_cache, raw_desc, bg_color);
    if (use_radiance_cache) {
        renderer->add_radiance_cache_pass(ctx, final_output);
    }
    if (use_denoiser) {
        final_output = renderer->add_atrous_denoise_passes(ctx, extent, raw_desc, final_output);
    }

    RenderFrameData    frame_data{};
    RenderFrameContext exec_ctx = renderer->features.prepare_context(ctx, frame_data);
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = final_output;
        if (!targets->depth.valid()) {
            targets->depth = ctx.depth_target;
        }
    }

    exec_ctx.invoke<RenderEvent::POST_PROCESS>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        final_output = targets->color;
    }

    if (renderer->tonemap_pass.valid()) {
        FrameGraphHandle<FrameGraphTexture> exposure_h{};
        if (exec_ctx.frame_data) {
            if (auto exp = exec_ctx.frame_data->try_get<AutoExposureTarget>()) {
                exposure_h = exp->exposure_data;
            }
        }
        auto tm_data = renderer->tonemap_pass.add(
            ctx.builder,
            final_output,
            extent,
            exposure_h,
            renderer->settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_output = tm_data.ldr_output;
    }

    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        targets->color = final_output;
    }
    exec_ctx.invoke<RenderEvent::OVERLAY>();
    exec_ctx.invoke<RenderEvent::FRAME_POST>();
    if (auto targets = exec_ctx.frame_data ? exec_ctx.frame_data->try_get<SceneTargets>() : nullptr) {
        final_output = targets->color;
    }

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer->accumulated_frames++;
    if (use_restir_di || use_restir_gi || use_restir_pt) {
        renderer->restir_history_index = 1u - renderer->restir_history_index;
        renderer->restir_history_valid = true;
    }
    renderer->rays_traced            = extent.width * extent.height * renderer->settings.samples_per_pixel;
    renderer->stats.primitives_count = triangles;
    renderer->stats.dispatch_calls++;

    return RenderFrameOutputs{
        .color = final_output,
        .depth = ctx.depth_target,
    };
}

namespace lyra::pathtracer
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
} // namespace lyra::pathtracer
