#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Passes/VolumetricCloudPass.h>
#include <Lyra/Rendering/Features/VolumetricFogFeature.h>

using namespace lyra;

void VolumetricFogFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE_POST, &VolumetricFogFeature::execute>(*this);
}

bool VolumetricFogFeature::init(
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

void VolumetricFogFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void VolumetricFogFeature::resize(uint /*width*/, uint /*height*/)
{
    pass.reset_history();
}

void VolumetricFogFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    VolumetricFogPassParams params = settings;
    params.color_target            = targets->color;
    params.depth_target            = targets->depth;
    params.view                    = ctx.view;
    params.scene                   = ctx.scene;
    params.time                    = ctx.time.total_time;

    if (auto* cloud_shadow = ctx.frame_data->try_get<CloudShadowData>()) {
        if (cloud_shadow->shadow_map.valid()) {
            params.cloud_shadow_map      = cloud_shadow->shadow_map;
            params.cloud_light_view_proj = cloud_shadow->light_view_proj;
        }
    }

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void VolumetricFogFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Global Density", settings.global_density, {.speed = 0.002f, .min = 0.0f, .max = 1.0f});
        ui::number("Height Falloff", settings.height_falloff, {.speed = 0.005f, .min = 0.0f, .max = 2.0f});
        ui::number("Base Height (m)", settings.base_height, {.speed = 0.25f});
        ui::number("Anisotropy (g)", settings.anisotropy, {.speed = 0.01f, .min = -0.95f, .max = 0.95f});
        ui::color("Global Albedo", settings.global_albedo);
        ui::number("Max Fog Distance (m)", settings.max_fog_distance, {.speed = 1.0f, .min = 10.0f, .max = 1000.0f});
        ui::number("Temporal Blend", settings.temporal_blend, {.speed = 0.01f, .min = 0.0f, .max = 0.98f});
        ui::integer("Depth Slices", (int&)settings.depth_slices, 4, 16, 128);
    });
}

bool VolumetricFogFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["global_density"].value<double>()) {
        settings.global_density = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["height_falloff"].value<double>()) {
        settings.height_falloff = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["base_height"].value<double>()) {
        settings.base_height = static_cast<float>(*val);
    }
    if (auto val = config["anisotropy"].value<double>()) {
        settings.anisotropy = std::clamp(static_cast<float>(*val), -0.95f, 0.95f);
    }
    if (auto val = config["max_fog_distance"].value<double>()) {
        settings.max_fog_distance = std::max(10.0f, static_cast<float>(*val));
    }
    if (auto val = config["temporal_blend"].value<double>()) {
        settings.temporal_blend = std::clamp(static_cast<float>(*val), 0.0f, 0.98f);
    }
    if (auto val = config["depth_slices"].value<int64_t>()) {
        settings.depth_slices = static_cast<uint>(std::clamp<int64_t>(*val, 16, 128));
    }
    return true;
}

TOML VolumetricFogFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("global_density", static_cast<double>(settings.global_density));
    tbl.insert_or_assign("height_falloff", static_cast<double>(settings.height_falloff));
    tbl.insert_or_assign("base_height", static_cast<double>(settings.base_height));
    tbl.insert_or_assign("anisotropy", static_cast<double>(settings.anisotropy));
    tbl.insert_or_assign("max_fog_distance", static_cast<double>(settings.max_fog_distance));
    tbl.insert_or_assign("temporal_blend", static_cast<double>(settings.temporal_blend));
    tbl.insert_or_assign("depth_slices", static_cast<int64_t>(settings.depth_slices));
    return tbl;
}
