#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

void VignetteFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::POST_PROCESS, &VignetteFeature::execute>(*this);
}

bool VignetteFeature::init(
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

    if (!pass.init(device, compiler, system_resources, cached_format, shader_cache, file_loader)) {
        return false;
    }
    return true;
}

void VignetteFeature::shutdown()
{
    pass.destroy();
}

void VignetteFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !settings.enabled) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.display_extent.width > 0 && ctx.display_extent.height > 0)
                             ? ctx.display_extent
                             : ctx.render_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    if (!pass.valid()) {
        return;
    }

    auto data      = pass.add(ctx.builder, targets->color, extent, cached_format, settings);
    targets->color = data.color_output;
}

void VignetteFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Intensity", settings.intensity, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        ui::number("Radius", settings.radius, {.speed = 0.01f, .min = 0.0f, .max = 2.0f});
        ui::number("Smoothness", settings.smoothness, {.speed = 0.01f, .min = 0.01f, .max = 1.0f});
        ui::number("Roundness", settings.roundness, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        ui::vec2("Center", settings.center, {.speed = 0.005f, .min = 0.0f, .max = 1.0f});
        ui::color("Color", settings.color);
    });
}

bool VignetteFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["intensity"].value<double>()) {
        settings.intensity = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto val = config["radius"].value<double>()) {
        settings.radius = std::clamp(static_cast<float>(*val), 0.0f, 2.0f);
    }
    if (auto val = config["smoothness"].value<double>()) {
        settings.smoothness = std::clamp(static_cast<float>(*val), 0.01f, 1.0f);
    }
    if (auto val = config["roundness"].value<double>()) {
        settings.roundness = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto arr = config["center"].as_array(); arr && arr->size() >= 2) {
        if (auto x = arr->get(0)->value<double>()) {
            settings.center.x = std::clamp(static_cast<float>(*x), 0.0f, 1.0f);
        }
        if (auto y = arr->get(1)->value<double>()) {
            settings.center.y = std::clamp(static_cast<float>(*y), 0.0f, 1.0f);
        }
    }
    if (auto arr = config["color"].as_array(); arr && arr->size() >= 3) {
        if (auto r = arr->get(0)->value<double>()) {
            settings.color.x = std::max(0.0f, static_cast<float>(*r));
        }
        if (auto g = arr->get(1)->value<double>()) {
            settings.color.y = std::max(0.0f, static_cast<float>(*g));
        }
        if (auto b = arr->get(2)->value<double>()) {
            settings.color.z = std::max(0.0f, static_cast<float>(*b));
        }
    }
    return true;
}

TOML VignetteFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("intensity", static_cast<double>(settings.intensity));
    tbl.insert_or_assign("radius", static_cast<double>(settings.radius));
    tbl.insert_or_assign("smoothness", static_cast<double>(settings.smoothness));
    tbl.insert_or_assign("roundness", static_cast<double>(settings.roundness));

    toml::array center_arr;
    center_arr.push_back(static_cast<double>(settings.center.x));
    center_arr.push_back(static_cast<double>(settings.center.y));
    tbl.insert_or_assign("center", std::move(center_arr));

    toml::array color_arr;
    color_arr.push_back(static_cast<double>(settings.color.x));
    color_arr.push_back(static_cast<double>(settings.color.y));
    color_arr.push_back(static_cast<double>(settings.color.z));
    tbl.insert_or_assign("color", std::move(color_arr));

    return tbl;
}
