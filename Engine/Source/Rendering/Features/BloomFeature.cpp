#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/BloomFeature.h>

using namespace lyra;

void BloomFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::POST_PROCESS, &BloomFeature::execute>(*this);
}

bool BloomFeature::init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache, FileLoader* file_loader)
{
    if (!device.valid()) {
        return false;
    }

    if (!pass.init(device, compiler, shader_cache, file_loader)) {
        return false;
    }

    initialized = true;
    return true;
}

void BloomFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void BloomFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !settings.enabled || !pass.valid()) {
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

    auto data = pass.add(ctx.builder, targets->color, extent, settings);
    ctx.publish<BloomTarget>(data.bloom_output);
}

void BloomFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Threshold", settings.threshold, {.speed = 0.05f, .min = 0.0f, .max = 10.0f});
        ui::number("Knee", settings.knee, {.speed = 0.02f, .min = 0.0f, .max = 1.0f});
        ui::number("Intensity", settings.intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Upsample Radius", settings.upsample_radius, {.speed = 0.05f, .min = 0.1f, .max = 4.0f});
    });
}

bool BloomFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["threshold"].value<double>()) {
        settings.threshold = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["knee"].value<double>()) {
        settings.knee = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto val = config["intensity"].value<double>()) {
        settings.intensity = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["upsample_radius"].value<double>()) {
        settings.upsample_radius = std::max(0.1f, static_cast<float>(*val));
    }
    return true;
}

TOML BloomFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("threshold", static_cast<double>(settings.threshold));
    tbl.insert_or_assign("knee", static_cast<double>(settings.knee));
    tbl.insert_or_assign("intensity", static_cast<double>(settings.intensity));
    tbl.insert_or_assign("upsample_radius", static_cast<double>(settings.upsample_radius));
    return tbl;
}
