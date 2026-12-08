#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/VolumetricCloudFeature.h>

using namespace lyra;

void VolumetricCloudFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::SHADOW, &VolumetricCloudFeature::execute_shadow>(*this);
    features.bind<RenderEvent::OPAQUE_POST, &VolumetricCloudFeature::execute>(*this);
}

bool VolumetricCloudFeature::init(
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

    if (!pass.init(device, compiler, cached_color_format, shader_cache, file_loader)) {
        return false;
    }

    initialized = true;
    return true;
}

void VolumetricCloudFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void VolumetricCloudFeature::execute_shadow(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !pass.valid() || !settings.enable_cloud_shadows) {
        return;
    }

    VolumetricCloudPassParams params = settings;
    params.view                      = ctx.view;
    params.scene                     = ctx.scene;
    params.time                      = ctx.time.total_time;

    auto shadow_data = pass.add_shadow_map(ctx.builder, params);
    if (shadow_data.shadow_map.valid()) {
        ctx.publish<CloudShadowData>(shadow_data);
    }
}

void VolumetricCloudFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    VolumetricCloudPassParams params = settings;
    params.color_target              = targets->color;
    params.depth_target              = targets->depth;
    params.view                      = ctx.view;
    params.scene                     = ctx.scene;
    params.time                      = ctx.time.total_time;
    params.enable_tonemap            = false;
    params.color_load_op             = GPULoadOp::LOAD;

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void VolumetricCloudFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Coverage", settings.coverage, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        ui::number("Density Scale", settings.density_scale, {.speed = 0.01f, .min = 0.0f, .max = 3.0f});
        ui::number("Cloud Type", settings.cloud_type, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        ui::number("Bottom Altitude (km)", settings.bottom_altitude, {.speed = 0.1f, .min = 0.2f, .max = 10.0f});
        ui::number("Top Altitude (km)", settings.top_altitude, {.speed = 0.1f, .min = 1.0f, .max = 20.0f});
        ui::number("Wind Speed", settings.wind_speed, {.speed = 0.005f, .min = 0.0f, .max = 1.0f});
        ui::integer("Max Steps", (int&)settings.max_steps, 1, 8, 128);
        ui::toggle("Cloud Shadows", settings.enable_cloud_shadows);
        ui::number("Shadow Strength", settings.shadow_strength, {.speed = 0.02f, .min = 0.0f, .max = 3.0f});
    });
}

bool VolumetricCloudFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["coverage"].value<double>()) {
        settings.coverage = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto val = config["density_scale"].value<double>()) {
        settings.density_scale = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["cloud_type"].value<double>()) {
        settings.cloud_type = std::clamp(static_cast<float>(*val), 0.0f, 1.0f);
    }
    if (auto val = config["bottom_altitude"].value<double>()) {
        settings.bottom_altitude = std::max(0.1f, static_cast<float>(*val));
    }
    if (auto val = config["top_altitude"].value<double>()) {
        settings.top_altitude = std::max(settings.bottom_altitude + 0.1f, static_cast<float>(*val));
    }
    if (auto val = config["wind_speed"].value<double>()) {
        settings.wind_speed = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["max_steps"].value<int64_t>()) {
        settings.max_steps = static_cast<uint>(std::clamp<int64_t>(*val, 8, 128));
    }
    if (auto val = config["enable_cloud_shadows"].value<bool>()) {
        settings.enable_cloud_shadows = *val;
    }
    if (auto val = config["shadow_strength"].value<double>()) {
        settings.shadow_strength = std::max(0.0f, static_cast<float>(*val));
    }
    return true;
}

TOML VolumetricCloudFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("coverage", static_cast<double>(settings.coverage));
    tbl.insert_or_assign("density_scale", static_cast<double>(settings.density_scale));
    tbl.insert_or_assign("cloud_type", static_cast<double>(settings.cloud_type));
    tbl.insert_or_assign("bottom_altitude", static_cast<double>(settings.bottom_altitude));
    tbl.insert_or_assign("top_altitude", static_cast<double>(settings.top_altitude));
    tbl.insert_or_assign("wind_speed", static_cast<double>(settings.wind_speed));
    tbl.insert_or_assign("max_steps", static_cast<int64_t>(settings.max_steps));
    tbl.insert_or_assign("enable_cloud_shadows", settings.enable_cloud_shadows);
    tbl.insert_or_assign("shadow_strength", static_cast<double>(settings.shadow_strength));
    return tbl;
}
