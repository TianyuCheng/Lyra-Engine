#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/FXAAFeature.h>

using namespace lyra;

void FXAAFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OVERLAY, &FXAAFeature::execute>(*this);
}

bool FXAAFeature::init(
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

    if (!pass.init(device, compiler, cached_format, shader_cache, file_loader)) {
        return false;
    }

    initialized = true;
    return true;
}

void FXAAFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void FXAAFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !settings.enabled) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.display_extent.width > 0 && ctx.display_extent.height > 0)
                             ? ctx.display_extent
                             : ctx.render_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    if (ctx.color_format != cached_format) {
        cached_format = ctx.color_format;
        pass.init(device, compiler, cached_format, shader_cache, file_loader);
    }

    if (!pass.valid()) {
        return;
    }

    auto data      = pass.add(ctx.builder, targets->color, extent, cached_format, settings);
    targets->color = data.color_output;
}

void FXAAFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Subpixel Quality", settings.subpixel_quality, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        ui::number("Edge Threshold", settings.edge_threshold, {.speed = 0.005f, .min = 0.063f, .max = 0.333f});
        ui::number("Edge Threshold Min", settings.edge_threshold_min, {.speed = 0.002f, .min = 0.0312f, .max = 0.0833f});
    });
}

bool FXAAFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["subpixel_quality"].value<double>()) {
        settings.subpixel_quality = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto val = config["edge_threshold"].value<double>()) {
        settings.edge_threshold = std::clamp(static_cast<float>(*val), 0.063f, 0.333f);
    }
    if (auto val = config["edge_threshold_min"].value<double>()) {
        settings.edge_threshold_min = std::clamp(static_cast<float>(*val), 0.0312f, 0.0833f);
    }
    return true;
}

TOML FXAAFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("subpixel_quality", static_cast<double>(settings.subpixel_quality));
    tbl.insert_or_assign("edge_threshold", static_cast<double>(settings.edge_threshold));
    tbl.insert_or_assign("edge_threshold_min", static_cast<double>(settings.edge_threshold_min));
    return tbl;
}
