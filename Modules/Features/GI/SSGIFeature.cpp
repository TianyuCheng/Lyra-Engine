#include <algorithm>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

void SSGIFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE_POST, &SSGIFeature::execute>(*this);
}

bool SSGIFeature::init(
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
    return true;
}

void SSGIFeature::shutdown()
{
    pass.destroy();
}

void SSGIFeature::resize(uint /*width*/, uint /*height*/)
{
    pass.reset_history();
}

void SSGIFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    SSGIPassParams params = settings;
    params.color_target   = targets->color;
    params.depth_target   = targets->depth;
    params.view           = ctx.view;

    if (auto* mv = ctx.frame_data->try_get<MotionVectorTarget>(); mv && mv->motion_vectors.valid()) {
        params.motion_target = mv->motion_vectors;
    }

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void SSGIFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Radius (m)", settings.radius, {.speed = 0.05f, .min = 0.1f, .max = 16.0f});
        ui::number("Thickness (m)", settings.thickness, {.speed = 0.01f, .min = 0.02f, .max = 4.0f});
        ui::number("AO Intensity", settings.ao_intensity, {.speed = 0.05f, .min = 0.0f, .max = 2.0f});
        ui::number("Indirect Intensity", settings.indirect_intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Temporal Blend", settings.temporal_blend, {.speed = 0.01f, .min = 0.0f, .max = 0.98f});
        ui::integer("Directions", (int&)settings.num_directions, 1, 1, 8);
        ui::integer("Steps", (int&)settings.num_steps, 1, 2, 16);
    });
}

bool SSGIFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["radius"].value<double>()) {
        settings.radius = std::clamp(static_cast<float>(*val), 0.1f, 16.0f);
    }
    if (auto val = config["thickness"].value<double>()) {
        settings.thickness = std::clamp(static_cast<float>(*val), 0.02f, 4.0f);
    }
    if (auto val = config["ao_intensity"].value<double>()) {
        settings.ao_intensity = std::clamp(static_cast<float>(*val), 0.0f, 2.0f);
    }
    if (auto val = config["indirect_intensity"].value<double>()) {
        settings.indirect_intensity = std::clamp(static_cast<float>(*val), 0.0f, 5.0f);
    }
    if (auto val = config["temporal_blend"].value<double>()) {
        settings.temporal_blend = std::clamp(static_cast<float>(*val), 0.0f, 0.98f);
    }
    if (auto val = config["num_directions"].value<int64_t>()) {
        settings.num_directions = static_cast<uint>(std::clamp<int64_t>(*val, 1, 8));
    }
    if (auto val = config["num_steps"].value<int64_t>()) {
        settings.num_steps = static_cast<uint>(std::clamp<int64_t>(*val, 2, 16));
    }
    if (auto val = config["debug_mode"].value<int64_t>()) {
        settings.debug_mode = static_cast<SSGIDebugMode>(std::clamp<int64_t>(*val, 0, 2));
    }
    return true;
}

TOML SSGIFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("radius", static_cast<double>(settings.radius));
    tbl.insert_or_assign("thickness", static_cast<double>(settings.thickness));
    tbl.insert_or_assign("ao_intensity", static_cast<double>(settings.ao_intensity));
    tbl.insert_or_assign("indirect_intensity", static_cast<double>(settings.indirect_intensity));
    tbl.insert_or_assign("temporal_blend", static_cast<double>(settings.temporal_blend));
    tbl.insert_or_assign("num_directions", static_cast<int64_t>(settings.num_directions));
    tbl.insert_or_assign("num_steps", static_cast<int64_t>(settings.num_steps));
    tbl.insert_or_assign("debug_mode", static_cast<int64_t>(settings.debug_mode));
    return tbl;
}
