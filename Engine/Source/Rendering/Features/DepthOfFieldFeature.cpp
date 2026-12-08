#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/DepthOfFieldFeature.h>

using namespace lyra;

void DepthOfFieldFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::POST_PROCESS, &DepthOfFieldFeature::execute>(*this);
}

bool DepthOfFieldFeature::init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache, FileLoader* file_loader)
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

void DepthOfFieldFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void DepthOfFieldFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled || !settings.enabled || !pass.valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    GPUExtent2D extent = (ctx.display_extent.width > 0 && ctx.display_extent.height > 0)
                             ? ctx.display_extent
                             : ctx.render_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    auto data      = pass.add(ctx.builder, targets->color, targets->depth, extent, ctx.view.near_plane, ctx.view.far_plane, settings);
    targets->color = data.dof_output;
}

void DepthOfFieldFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Focal Distance", settings.focal_distance, {.speed = 0.1f, .min = 0.1f, .max = 500.0f});
        ui::number("Focal Length", settings.focal_length, {.speed = 0.005f, .min = 0.01f, .max = 0.5f});
        ui::number("Aperture (f-stop)", settings.aperture_f_stop, {.speed = 0.1f, .min = 1.0f, .max = 22.0f});
        ui::number("Max CoC Radius", settings.max_coc_radius, {.speed = 0.5f, .min = 1.0f, .max = 64.0f});
    });
}

bool DepthOfFieldFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["focal_distance"].value<double>()) {
        settings.focal_distance = std::max(0.1f, static_cast<float>(*val));
    }
    if (auto val = config["focal_length"].value<double>()) {
        settings.focal_length = std::max(0.01f, static_cast<float>(*val));
    }
    if (auto val = config["aperture_f_stop"].value<double>()) {
        settings.aperture_f_stop = std::clamp(static_cast<float>(*val), 1.0f, 22.0f);
    }
    if (auto val = config["max_coc_radius"].value<double>()) {
        settings.max_coc_radius = std::clamp(static_cast<float>(*val), 1.0f, 64.0f);
    }
    return true;
}

TOML DepthOfFieldFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("focal_distance", static_cast<double>(settings.focal_distance));
    tbl.insert_or_assign("focal_length", static_cast<double>(settings.focal_length));
    tbl.insert_or_assign("aperture_f_stop", static_cast<double>(settings.aperture_f_stop));
    tbl.insert_or_assign("max_coc_radius", static_cast<double>(settings.max_coc_radius));
    return tbl;
}
