#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

void TAAFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::UPSCALE, &TAAFeature::execute>(*this);
}

bool TAAFeature::init(
    GPUDevice    in_device,
    Compiler     in_compiler,
    ShaderCache* shader_cache,
    FileLoader*  file_loader)
{
    device   = in_device;
    compiler = in_compiler;

    if (!device.valid()) {
        return false;
    }

    if (!motion_vector_pass.init(device, compiler, GPUTextureFormat::DEPTH32FLOAT, shader_cache, file_loader)) {
        return false;
    }

    if (!taa_pass.init(device, compiler, system_resources, shader_cache, file_loader)) {
        motion_vector_pass.destroy();
        return false;
    }
    return true;
}

void TAAFeature::shutdown()
{
    taa_pass.destroy();
    motion_vector_pass.destroy();
}

void TAAFeature::resize(uint width, uint height)
{
    (void)width;
    (void)height;
    taa_pass.reset_history();
}

void TAAFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !settings.enabled || !taa_pass.valid()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    // reuse renderer-provided motion vectors when available (e.g. GPUDriven)
    FrameGraphHandle<FrameGraphTexture> motion_vectors{};
    if (auto mv = ctx.frame_data->try_get<MotionVectorTarget>()) {
        motion_vectors = mv->motion_vectors;
    } else if (motion_vector_pass.valid()) {
        RenderView view       = ctx.view;
        view.render_extent    = extent;
        const CullResult* vis = ctx.frame_data ? ctx.frame_data->try_get<CullResult>() : nullptr;
        if (!vis && ctx.render_world && ctx.frame_arena) {
            vis = ctx.publish<CullResult>(ctx.cull().frustum(ctx.view).execute(ctx.frame_arena));
        }
        auto mv_data = motion_vector_pass.add(
            ctx.builder,
            view,
            ctx.scene,
            targets->depth,
            extent,
            vis ? vis->mesh_indices : View<uint>{},
            vis != nullptr);
        motion_vectors = mv_data.motion_vectors;
        ctx.publish<MotionVectorTarget>(motion_vectors);
    }

    if (!motion_vectors.valid()) {
        return;
    }

    auto taa_data  = taa_pass.add(ctx.builder, targets->color, targets->depth, motion_vectors, extent, settings);
    targets->color = taa_data.color_output;
}

void TAAFeature::inspect()
{
    ui::properties([&]() {
        ui::number("TAA Blend Factor", settings.blend_factor, {.speed = 0.005f, .min = 0.01f, .max = 0.5f});
        ui::number("TAA Variance Gamma", settings.variance_gamma, {.speed = 0.05f, .min = 0.5f, .max = 3.0f});
    });
}

bool TAAFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["blend_factor"].value<double>()) {
        settings.blend_factor = std::clamp(static_cast<float>(*val), 0.01f, 0.5f);
    }
    if (auto val = config["variance_gamma"].value<double>()) {
        settings.variance_gamma = std::clamp(static_cast<float>(*val), 0.5f, 3.0f);
    }
    return true;
}

TOML TAAFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("blend_factor", static_cast<double>(settings.blend_factor));
    tbl.insert_or_assign("variance_gamma", static_cast<double>(settings.variance_gamma));
    return tbl;
}
