#include <algorithm>

#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/DDGIFeature.h>

using namespace lyra;

void DDGIFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE_POST, &DDGIFeature::execute>(*this);
}

bool DDGIFeature::init(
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

void DDGIFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void DDGIFeature::resize(uint /*width*/, uint /*height*/)
{
    pass.reset_history();
}

void DDGIFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    DDGIPassParams params = settings;
    params.color_target   = targets->color;
    params.depth_target   = targets->depth;
    params.view           = ctx.view;
    params.scene          = ctx.scene;

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void DDGIFeature::inspect()
{
    ui::properties([&]() {
        ui::toggle("Follow Camera (Scroll)", settings.follow_camera);
        ui::number("Probe Spacing (m)", settings.probe_spacing, {.speed = 0.05f, .min = 0.25f, .max = 8.0f});
        ui::integer("Rays Per Probe", (int&)settings.rays_per_probe, 16, 32, 256);
        ui::number("Hysteresis", settings.hysteresis, {.speed = 0.01f, .min = 0.0f, .max = 0.99f});
        ui::number("Indirect Intensity", settings.indirect_intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Max Ray Distance (m)", settings.max_ray_distance, {.speed = 1.0f, .min = 2.0f, .max = 128.0f});
        ui::number("Normal Bias", settings.normal_bias, {.speed = 0.02f, .min = 0.0f, .max = 2.0f});
        ui::number("Chebyshev Bias", settings.chebyshev_bias, {.speed = 0.002f, .min = 0.001f, .max = 0.5f});
        ui::toggle("Probe Relocation", settings.enable_relocation);
        ui::toggle("Probe Classification", settings.enable_classify);
    });
}

bool DDGIFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["follow_camera"].value<bool>()) {
        settings.follow_camera = *val;
    }
    if (auto val = config["probe_spacing"].value<double>()) {
        settings.probe_spacing = std::clamp(static_cast<float>(*val), 0.25f, 8.0f);
    }
    if (auto val = config["rays_per_probe"].value<int64_t>()) {
        settings.rays_per_probe = static_cast<uint>(std::clamp<int64_t>(*val, 16, 256));
    }
    if (auto val = config["hysteresis"].value<double>()) {
        settings.hysteresis = std::clamp(static_cast<float>(*val), 0.0f, 0.99f);
    }
    if (auto val = config["indirect_intensity"].value<double>()) {
        settings.indirect_intensity = std::clamp(static_cast<float>(*val), 0.0f, 5.0f);
    }
    if (auto val = config["max_ray_distance"].value<double>()) {
        settings.max_ray_distance = std::clamp(static_cast<float>(*val), 2.0f, 128.0f);
    }
    if (auto val = config["normal_bias"].value<double>()) {
        settings.normal_bias = std::clamp(static_cast<float>(*val), 0.0f, 2.0f);
    }
    if (auto val = config["chebyshev_bias"].value<double>()) {
        settings.chebyshev_bias = std::clamp(static_cast<float>(*val), 0.001f, 0.5f);
    }
    if (auto val = config["enable_relocation"].value<bool>()) {
        settings.enable_relocation = *val;
    }
    if (auto val = config["enable_classify"].value<bool>()) {
        settings.enable_classify = *val;
    }
    return true;
}

TOML DDGIFeature::serialize() const
{
    TOML tbl;
    tbl.insert("enabled", enabled);
    tbl.insert("follow_camera", settings.follow_camera);
    tbl.insert("probe_spacing", static_cast<double>(settings.probe_spacing));
    tbl.insert("rays_per_probe", static_cast<int64_t>(settings.rays_per_probe));
    tbl.insert("hysteresis", static_cast<double>(settings.hysteresis));
    tbl.insert("indirect_intensity", static_cast<double>(settings.indirect_intensity));
    tbl.insert("max_ray_distance", static_cast<double>(settings.max_ray_distance));
    tbl.insert("normal_bias", static_cast<double>(settings.normal_bias));
    tbl.insert("chebyshev_bias", static_cast<double>(settings.chebyshev_bias));
    tbl.insert("enable_relocation", settings.enable_relocation);
    tbl.insert("enable_classify", settings.enable_classify);
    return tbl;
}
