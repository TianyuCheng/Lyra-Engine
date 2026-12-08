#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/OceanFeature.h>

using namespace lyra;

void OceanFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::TRANSPARENT, &OceanFeature::execute>(*this);
}

bool OceanFeature::init(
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

    if (!pass.init(device, compiler, cached_color_format, cached_depth_format, 128, 128, 80.0f, 80.0f, shader_cache, file_loader)) {
        return false;
    }

    initialized = true;
    return true;
}

void OceanFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void OceanFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    if (ctx.depth_format != cached_depth_format) {
        cached_depth_format = ctx.depth_format;
        pass.init(device, compiler, cached_color_format, cached_depth_format, 128, 128, 80.0f, 80.0f, shader_cache, file_loader);
    }

    if (!pass.valid()) {
        return;
    }

    OceanPassParams params = settings;
    params.color_target    = targets->color;
    params.depth_target    = targets->depth;
    params.view            = ctx.view;
    params.scene           = ctx.scene;
    params.time            = ctx.time.total_time;
    params.color_load_op   = GPULoadOp::LOAD;
    params.depth_load_op   = GPULoadOp::LOAD;

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
    targets->depth = data.depth_output;
}

void OceanFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Water Depth", settings.water_depth, {.speed = 0.25f, .min = 0.5f, .max = 200.0f});
        ui::number("Water Clarity", settings.water_clarity, {.speed = 0.05f, .min = 0.05f, .max = 10.0f});
        ui::number("Wave Speed", settings.wave_speed, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Roughness", settings.roughness, {.speed = 0.01f, .min = 0.01f, .max = 1.0f});
        ui::number("Foam Scale", settings.foam_scale, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
    });
}

bool OceanFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["water_depth"].value<double>()) {
        settings.water_depth = std::max(0.5f, static_cast<float>(*val));
    }
    if (auto val = config["water_clarity"].value<double>()) {
        settings.water_clarity = std::max(0.05f, static_cast<float>(*val));
    }
    if (auto val = config["wave_speed"].value<double>()) {
        settings.wave_speed = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["roughness"].value<double>()) {
        settings.roughness = std::clamp(static_cast<float>(*val), 0.01f, 1.0f);
    }
    if (auto val = config["foam_scale"].value<double>()) {
        settings.foam_scale = std::max(0.0f, static_cast<float>(*val));
    }
    return true;
}

TOML OceanFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("water_depth", static_cast<double>(settings.water_depth));
    tbl.insert_or_assign("water_clarity", static_cast<double>(settings.water_clarity));
    tbl.insert_or_assign("wave_speed", static_cast<double>(settings.wave_speed));
    tbl.insert_or_assign("roughness", static_cast<double>(settings.roughness));
    tbl.insert_or_assign("foam_scale", static_cast<double>(settings.foam_scale));
    return tbl;
}
