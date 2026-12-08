#include <algorithm>

#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/SurfelGIFeature.h>

using namespace lyra;

void SurfelGIFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE_POST, &SurfelGIFeature::execute>(*this);
}

bool SurfelGIFeature::init(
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

void SurfelGIFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void SurfelGIFeature::resize(uint /*width*/, uint /*height*/)
{
    pass.reset_history();
}

void SurfelGIFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    SurfelGIPassParams params = settings;
    params.color_target       = targets->color;
    params.depth_target       = targets->depth;
    params.view               = ctx.view;
    params.scene              = ctx.scene;
    params.time               = ctx.time.total_time;

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void SurfelGIFeature::inspect()
{
    ui::properties([&]() {
        ui::integer("Max Surfels", (int&)settings.max_surfels, 1024, 4096, 131072);
        ui::number("Surfel Radius (m)", settings.surfel_radius, {.speed = 0.02f, .min = 0.05f, .max = 2.0f});
        ui::number("Hash Cell Size (m)", settings.cell_size, {.speed = 0.05f, .min = 0.1f, .max = 4.0f});
        ui::integer("Rays Per Surfel", (int&)settings.rays_per_surfel, 1, 1, 32);
        ui::number("Temporal Blend", settings.temporal_blend, {.speed = 0.01f, .min = 0.0f, .max = 0.98f});
        ui::number("Indirect Intensity", settings.indirect_intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Max Ray Distance (m)", settings.max_ray_distance, {.speed = 1.0f, .min = 2.0f, .max = 128.0f});
        ui::toggle("Use Hardware RT", settings.use_ray_tracing);
    });
}

bool SurfelGIFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["max_surfels"].value<int64_t>()) {
        settings.max_surfels = static_cast<uint>(std::clamp<int64_t>(*val, 4096, 131072));
    }
    if (auto val = config["surfel_radius"].value<double>()) {
        settings.surfel_radius = std::clamp(static_cast<float>(*val), 0.05f, 2.0f);
    }
    if (auto val = config["cell_size"].value<double>()) {
        settings.cell_size = std::clamp(static_cast<float>(*val), 0.1f, 4.0f);
    }
    if (auto val = config["rays_per_surfel"].value<int64_t>()) {
        settings.rays_per_surfel = static_cast<uint>(std::clamp<int64_t>(*val, 1, 32));
    }
    if (auto val = config["temporal_blend"].value<double>()) {
        settings.temporal_blend = std::clamp(static_cast<float>(*val), 0.0f, 0.98f);
    }
    if (auto val = config["indirect_intensity"].value<double>()) {
        settings.indirect_intensity = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["max_ray_distance"].value<double>()) {
        settings.max_ray_distance = std::clamp(static_cast<float>(*val), 2.0f, 128.0f);
    }
    if (auto val = config["use_ray_tracing"].value<bool>()) {
        settings.use_ray_tracing = *val;
    }
    return true;
}

TOML SurfelGIFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("max_surfels", static_cast<int64_t>(settings.max_surfels));
    tbl.insert_or_assign("surfel_radius", static_cast<double>(settings.surfel_radius));
    tbl.insert_or_assign("cell_size", static_cast<double>(settings.cell_size));
    tbl.insert_or_assign("rays_per_surfel", static_cast<int64_t>(settings.rays_per_surfel));
    tbl.insert_or_assign("temporal_blend", static_cast<double>(settings.temporal_blend));
    tbl.insert_or_assign("indirect_intensity", static_cast<double>(settings.indirect_intensity));
    tbl.insert_or_assign("max_ray_distance", static_cast<double>(settings.max_ray_distance));
    tbl.insert_or_assign("use_ray_tracing", settings.use_ray_tracing);
    return tbl;
}
