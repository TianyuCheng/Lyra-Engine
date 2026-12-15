#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

void GaussianSplatFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::TRANSPARENT, &GaussianSplatFeature::execute>(*this);
}

bool GaussianSplatFeature::init(
    GPUDevice    in_device,
    Compiler     in_compiler,
    ShaderCache* in_shader_cache,
    FileLoader*  in_file_loader)
{
    device       = in_device;
    compiler     = in_compiler;
    shader_cache = in_shader_cache;
    file_loader  = in_file_loader;

    if (!device.valid()) {
        return false;
    }

    if (!pass.init(device, compiler, cached_color_format, cached_depth_format, shader_cache, file_loader)) {
        return false;
    }
    return true;
}

void GaussianSplatFeature::shutdown()
{
    pass.destroy();
}

void GaussianSplatFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || ctx.scene.gaussian_splats.empty()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid()) {
        return;
    }

    const GPUTextureFormat           target_color = ctx.color_format;
    const Optional<GPUTextureFormat> target_depth = targets->depth.valid() ? Optional<GPUTextureFormat>(ctx.depth_format) : std::nullopt;
    if (target_color != cached_color_format || target_depth != cached_depth_format) {
        cached_color_format = target_color;
        cached_depth_format = target_depth;
        if (!pass.init(device, compiler, cached_color_format, cached_depth_format, shader_cache, file_loader)) {
            return;
        }
    }

    GaussianSplatPassParams p = settings;
    p.color_target            = targets->color;
    p.depth_target            = targets->depth;
    p.view                    = ctx.view;
    p.scene                   = ctx.scene;
    p.color_load_op           = GPULoadOp::LOAD;
    p.depth_load_op           = GPULoadOp::LOAD;
    if (ctx.render_world && ctx.frame_arena) {
        auto vis                = ctx.cull()
                                      .frustum(ctx.view)
                                      .primitives(CullPrimitiveType::GAUSSIAN_SPLAT)
                                      .execute(ctx.frame_arena);
        p.visible_splat_indices = vis.gaussian_splat_indices;
        p.has_visibility        = true;
    }

    const auto out = pass.add(ctx.builder, p);
    targets->color = out.color_output;
}

void GaussianSplatFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Opacity Scale", settings.opacity_scale, {.speed = 0.01f, .min = 0.0f, .max = 2.0f});
        float sh_deg = static_cast<float>(settings.max_sh_degree);
        ui::number(
            "Max SH Degree",
            sh_deg,
            [&]() {
                settings.max_sh_degree = static_cast<uint>(std::clamp(sh_deg, 0.0f, 3.0f));
            },
            {.speed = 1.0f, .min = 0.0f, .max = 3.0f});
    });
}

bool GaussianSplatFeature::configure(const TOML& config)
{
    if (auto v = config["enabled"].value<bool>()) {
        enabled = *v;
    }
    if (auto v = config["opacity_scale"].value<double>()) {
        settings.opacity_scale = static_cast<float>(*v);
    }
    if (auto v = config["max_sh_degree"].value<int64_t>()) {
        settings.max_sh_degree = static_cast<uint>(std::clamp<int64_t>(*v, 0, 3));
    }
    return true;
}

TOML GaussianSplatFeature::serialize() const
{
    TOML out;
    out.insert("enabled", enabled);
    out.insert("opacity_scale", static_cast<double>(settings.opacity_scale));
    out.insert("max_sh_degree", static_cast<int64_t>(settings.max_sh_degree));
    return out;
}
