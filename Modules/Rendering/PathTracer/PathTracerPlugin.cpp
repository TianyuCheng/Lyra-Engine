#include "PathTracerRenderer.h"

#include <Lyra/Rendering.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/UISystem.hpp>

using namespace lyra;

static CString get_name()
{
    return "PathTracer";
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererFeature::HARDWARE_RAYTRACING |
                                  RendererFeature::ACCUMULATION |
                                  RendererFeature::POST_PROCESSING |
                                  RendererFeature::DEBUG_VISUALIZATION;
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
        instance->init(descriptor.device, descriptor.compiler);
    }

    out_handle = RendererHandle(instance.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->cleanup();
        delete ptr;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->descriptor.initial_extent = {width, height};
        if (ptr->accumulation_extent.width != width || ptr->accumulation_extent.height != height) {
            if (ptr->accumulation_view.valid()) ptr->accumulation_view.destroy();
            if (ptr->accumulation_tex.valid()) ptr->accumulation_tex.destroy();
            ptr->accumulation_extent = {0, 0};
            ptr->destroy_restir_resources();
        }
        ptr->accumulated_frames = 0;
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->settings.from_toml(config);
        ptr->accumulated_frames = 0;
        return true;
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        return ptr->settings.to_toml();
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto ptr = handle.as_type<PathTracerRenderer>()) {
        ptr->settings.draw_inspector();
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

static FrameGraph::TextureHandle render(RendererHandle handle, const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<PathTracerRenderer>();
    if (!renderer) {
        return ctx.color_target;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return ctx.color_target;
    }

    // reset temporal accumulation if camera moved
    Matrix4x4 cur_view_proj = ctx.view.projection * ctx.view.view;
    if (cur_view_proj != renderer->prev_view_proj) {
        renderer->accumulated_frames = 0;
        renderer->prev_view_proj     = cur_view_proj;
    }

    // lazy initialization if needed
    if (!renderer->path_trace_pipeline.valid() && !renderer->rt_pipeline.valid()) {
        auto comp = renderer->compiler.handle.valid()
                        ? renderer->compiler
                        : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            renderer->init(renderer->device, comp);
        }
    }

    renderer->ensure_accumulation_texture(extent);

    // resolve active tlas
    GPUTlasHandle active_tlas = ctx.scene.scene_tlas;
    if (!active_tlas.valid()) {
        renderer->setup_fallback_as(renderer->device);
        active_tlas = renderer->fallback_tlas;
    }

    bool use_denoiser = renderer->settings.enable_denoiser &&
                        renderer->settings.denoiser_iterations > 0 &&
                        renderer->atrous_pipeline.valid();

    bool use_restir_di = renderer->settings.enable_restir_di &&
                         renderer->restir_initial_pipeline.valid() &&
                         renderer->restir_temporal_pipeline.valid() &&
                         renderer->restir_spatial_pipeline.valid();

    bool use_restir_gi = renderer->settings.enable_restir_gi &&
                         renderer->restir_gi_initial_pipeline.valid() &&
                         renderer->restir_gi_temporal_pipeline.valid() &&
                         renderer->restir_gi_spatial_pipeline.valid();

    bool use_radiance_cache = renderer->settings.enable_radiance_cache &&
                              renderer->radiance_cache_pipeline.valid();

    renderer->ensure_restir_resources(extent, use_restir_di, use_restir_gi);
    renderer->ensure_radiance_cache_resources(use_radiance_cache);

    if (use_restir_di) {
        renderer->add_restir_di_pass(ctx, extent, active_tlas);
    }
    if (use_restir_gi) {
        renderer->add_restir_gi_pass(ctx, extent, active_tlas, use_restir_di);
    }

    GPUTextureDescriptor raw_desc{};
    raw_desc.label           = "path_tracer_raw";
    raw_desc.dimension       = GPUTextureDimension::x2D;
    raw_desc.size            = GPUExtent3D{extent.width, extent.height, 1};
    raw_desc.format          = GPUTextureFormat::RGBA16FLOAT;
    raw_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
    raw_desc.mip_level_count = 1;

    FrameGraphHandle<FrameGraphTexture> final_output = renderer->add_path_tracer_pass(ctx, extent, active_tlas, use_denoiser, use_restir_di, use_restir_gi, use_radiance_cache, raw_desc);
    if (use_radiance_cache) {
        renderer->add_radiance_cache_pass(ctx, final_output);
    }
    if (use_denoiser) {
        final_output = renderer->add_atrous_denoise_passes(ctx, extent, raw_desc, final_output);
    }

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer->accumulated_frames++;
    if (use_restir_di || use_restir_gi) {
        renderer->restir_history_index = 1u - renderer->restir_history_index;
        renderer->restir_history_valid = true;
    }
    renderer->rays_traced            = extent.width * extent.height * renderer->settings.samples_per_pixel;
    renderer->stats.primitives_count = triangles;
    renderer->stats.dispatch_calls++;

    if (ctx.outputs && ctx.depth_target.valid()) {
        ctx.outputs->depth = ctx.depth_target;
    }

    return final_output;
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
