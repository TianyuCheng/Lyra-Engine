#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/AutoExposureFeature.h>

using namespace lyra;

void AutoExposureFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::POST_PROCESS, &AutoExposureFeature::execute>(*this);
}

bool AutoExposureFeature::init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache, FileLoader* file_loader)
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

void AutoExposureFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void AutoExposureFeature::execute(const RenderFrameContext& ctx)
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

    float dt   = ctx.time.delta_time > 0.0f ? ctx.time.delta_time : 0.016f;
    auto  data = pass.add(ctx.builder, targets->color, extent, dt, settings);
    ctx.publish<AutoExposureTarget>(data.exposure_data);
}

void AutoExposureFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Min EV", settings.min_ev, {.speed = 0.1f, .min = -10.0f, .max = 10.0f});
        ui::number("Max EV", settings.max_ev, {.speed = 0.1f, .min = 0.0f, .max = 24.0f});
        ui::number("Speed Up", settings.speed_up, {.speed = 0.1f, .min = 0.1f, .max = 20.0f});
        ui::number("Speed Down", settings.speed_down, {.speed = 0.1f, .min = 0.1f, .max = 20.0f});
    });
}

bool AutoExposureFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["min_ev"].value<double>()) {
        settings.min_ev = static_cast<float>(*val);
    }
    if (auto val = config["max_ev"].value<double>()) {
        settings.max_ev = static_cast<float>(*val);
    }
    if (auto val = config["speed_up"].value<double>()) {
        settings.speed_up = std::max(0.01f, static_cast<float>(*val));
    }
    if (auto val = config["speed_down"].value<double>()) {
        settings.speed_down = std::max(0.01f, static_cast<float>(*val));
    }
    if (auto val = config["low_percent"].value<double>()) {
        settings.low_percent = std::clamp(static_cast<float>(*val), 0.0f, 0.99f);
    }
    if (auto val = config["high_percent"].value<double>()) {
        settings.high_percent = std::clamp(static_cast<float>(*val), 0.01f, 1.0f);
    }
    return true;
}

TOML AutoExposureFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("min_ev", static_cast<double>(settings.min_ev));
    tbl.insert_or_assign("max_ev", static_cast<double>(settings.max_ev));
    tbl.insert_or_assign("speed_up", static_cast<double>(settings.speed_up));
    tbl.insert_or_assign("speed_down", static_cast<double>(settings.speed_down));
    tbl.insert_or_assign("low_percent", static_cast<double>(settings.low_percent));
    tbl.insert_or_assign("high_percent", static_cast<double>(settings.high_percent));
    return tbl;
}
