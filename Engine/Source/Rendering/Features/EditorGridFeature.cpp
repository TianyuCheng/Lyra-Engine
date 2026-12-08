#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/Rendering/Features/EditorGridFeature.h>

using namespace lyra;

void EditorGridFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OVERLAY, &EditorGridFeature::execute>(*this);
}

bool EditorGridFeature::init(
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

    if (!pass.init(device, compiler, cached_color_format, cached_depth_format, shader_cache, file_loader)) {
        return false;
    }

    initialized = true;
    return true;
}

void EditorGridFeature::shutdown()
{
    pass.destroy();
    initialized = false;
}

void EditorGridFeature::execute(const RenderFrameContext& ctx)
{
    if (!initialized || !enabled) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    if (ctx.color_format != cached_color_format || ctx.depth_format != cached_depth_format) {
        cached_color_format = ctx.color_format;
        cached_depth_format = ctx.depth_format;
        pass.init(device, compiler, cached_color_format, cached_depth_format, shader_cache, file_loader);
    }

    if (!pass.valid()) {
        return;
    }

    auto data      = pass.add(ctx.builder, targets->color, targets->depth, ctx.view, settings);
    targets->color = data.color_output;
}

void EditorGridFeature::inspect()
{
    ui::properties([&]() {
        ui::number("Scale", settings.scale, {.speed = 0.05f, .min = 0.01f, .max = 100.0f});
        ui::number("Plane Height", settings.plane_height, {.speed = 0.05f, .min = -1000.0f, .max = 1000.0f});
        ui::toggle("Show Axes", settings.show_axes);
        ui::toggle("Show Subgrid", settings.show_subgrid);
    });
}

bool EditorGridFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["scale"].value<double>()) {
        settings.scale = std::max(0.01f, static_cast<float>(*val));
    }
    if (auto val = config["plane_height"].value<double>()) {
        settings.plane_height = static_cast<float>(*val);
    }
    if (auto val = config["show_axes"].value<bool>()) {
        settings.show_axes = *val;
    }
    if (auto val = config["show_subgrid"].value<bool>()) {
        settings.show_subgrid = *val;
    }
    return true;
}

TOML EditorGridFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("scale", static_cast<double>(settings.scale));
    tbl.insert_or_assign("plane_height", static_cast<double>(settings.plane_height));
    tbl.insert_or_assign("show_axes", settings.show_axes);
    tbl.insert_or_assign("show_subgrid", settings.show_subgrid);
    return tbl;
}
