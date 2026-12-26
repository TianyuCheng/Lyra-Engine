#include <Lyra/Rendering.hpp>

using namespace lyra;

void PathTracerFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE, &PathTracerFeature::execute>(*this);
}

bool PathTracerFeature::init(const RenderInitContext& ctx)
{
    renderer.descriptor.device       = ctx.device;
    renderer.descriptor.compiler     = ctx.compiler;
    renderer.descriptor.shader_cache = ctx.shader_cache;
    renderer.descriptor.file_loader  = ctx.file_loader;
    return renderer.init(ctx);
}

void PathTracerFeature::shutdown()
{
    renderer.cleanup();
}

void PathTracerFeature::resize(uint width, uint height)
{
    if (renderer.accumulation_extent.width != width || renderer.accumulation_extent.height != height) {
        if (renderer.accumulation_view.valid()) renderer.accumulation_view.destroy();
        if (renderer.accumulation_tex.valid()) renderer.accumulation_tex.destroy();
        renderer.accumulation_extent = {0, 0};
        renderer.destroy_restir_resources();
    }
    renderer.accumulated_frames = 0;
}

void PathTracerFeature::inspect()
{
    renderer.settings.draw_inspector();
}

bool PathTracerFeature::configure(const TOML& config)
{
    renderer.settings.from_toml(config);
    renderer.accumulated_frames = 0;
    return true;
}

TOML PathTracerFeature::serialize() const
{
    return renderer.settings.to_toml();
}

void PathTracerFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !valid()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    Matrix4x4 cur_view_proj = ctx.view.projection * ctx.view.view;
    if (cur_view_proj != renderer.prev_view_proj || renderer.scene_revision != ctx.scene.ray_tracing_revision) {
        renderer.scene_revision             = ctx.scene.ray_tracing_revision;
        renderer.radiance_cache_needs_clear = true;
        renderer.restir_direct_init = renderer.restir_gi_init = renderer.restir_pt_init = false;
        renderer.accumulated_frames                                                     = 0;
        renderer.prev_view_proj                                                         = cur_view_proj;
    }

    renderer.ensure_accumulation_texture(extent);

    GPUTlasHandle active_tlas = ctx.scene.scene_tlas;
    if (!ctx.scene.has_ray_tracing_scene()) {
        renderer.accumulated_frames = 0;
        return;
    }

    bool use_denoiser = renderer.settings.enable_denoiser &&
                        renderer.settings.denoiser_iterations > 0 &&
                        renderer.atrous_pipeline.valid();

    bool use_restir_pt = renderer.settings.enable_restir_pt &&
                         renderer.restir_pt_initial_pipeline.valid() &&
                         renderer.restir_pt_temporal_pipeline.valid() &&
                         renderer.restir_pt_spatial_pipeline.valid();

    bool use_restir_di = !use_restir_pt &&
                         renderer.settings.enable_restir_di &&
                         renderer.restir_initial_pipeline.valid() &&
                         renderer.restir_temporal_pipeline.valid() &&
                         renderer.restir_spatial_pipeline.valid();

    bool use_restir_gi = !use_restir_pt &&
                         renderer.settings.enable_restir_gi &&
                         renderer.restir_gi_initial_pipeline.valid() &&
                         renderer.restir_gi_temporal_pipeline.valid() &&
                         renderer.restir_gi_spatial_pipeline.valid();

    bool use_radiance_cache = renderer.settings.enable_radiance_cache &&
                              renderer.radiance_cache_pipeline.valid();

    renderer.ensure_restir_resources(extent, use_restir_di, use_restir_gi, use_restir_pt);
    renderer.ensure_radiance_cache_resources(use_radiance_cache);

    if (use_restir_pt) {
        renderer.add_restir_pt_pass(ctx, extent, active_tlas, use_radiance_cache);
    } else {
        if (use_restir_di) {
            renderer.add_restir_di_pass(ctx, extent, active_tlas);
        }
        if (use_restir_gi) {
            renderer.add_restir_gi_pass(ctx, extent, active_tlas, use_restir_di);
        }
    }

    GPUTextureDescriptor raw_desc{};
    raw_desc.label           = "path_tracer_raw";
    raw_desc.dimension       = GPUTextureDimension::x2D;
    raw_desc.size            = GPUExtent3D{extent.width, extent.height, 1};
    raw_desc.format          = GPUTextureFormat::RGBA16FLOAT;
    raw_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
    raw_desc.mip_level_count = 1;

    FrameGraphHandle<FrameGraphTexture> final_output = renderer.add_path_tracer_pass(ctx, extent, active_tlas, use_denoiser, use_restir_di, use_restir_gi, use_restir_pt, use_radiance_cache, raw_desc, targets->color);
    if (use_radiance_cache) {
        renderer.add_radiance_cache_pass(ctx, final_output);
    }
    if (use_denoiser) {
        final_output = renderer.add_atrous_denoise_passes(ctx, extent, raw_desc, final_output);
    }

    targets->color = final_output;

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer.accumulated_frames++;
    if (use_restir_di || use_restir_gi || use_restir_pt) {
        renderer.restir_history_index = 1u - renderer.restir_history_index;
        renderer.restir_history_valid = true;
    }
    renderer.rays_traced            = extent.width * extent.height * renderer.settings.samples_per_pixel;
    renderer.stats.primitives_count = triangles;
    renderer.stats.dispatch_calls++;
}

void PathTracerFeature::set_color_format(GPUTextureFormat color_fmt)
{
    renderer.cached_color_format = color_fmt;
}

void PathTracerFeature::get_statistics(RendererStats& out_stats) const
{
    out_stats = renderer.stats;
}

bool PathTracerFeature::valid() const
{
    return renderer.path_trace_pipeline.valid();
}
