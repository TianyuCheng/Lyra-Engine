#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

void VoxelGIFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE_POST, &VoxelGIFeature::execute>(*this);
}

bool VoxelGIFeature::init(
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

    if (!pass.init(device, compiler, system_resources, cached_color_format, shader_cache, file_loader)) {
        return false;
    }
    return true;
}

void VoxelGIFeature::shutdown()
{
    pass.destroy();
}

void VoxelGIFeature::resize(uint /*width*/, uint /*height*/)
{
    pass.reset_history();
}

void VoxelGIFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !pass.valid()) {
        return;
    }

    auto targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets || !targets->color.valid() || !targets->depth.valid()) {
        return;
    }

    VoxelGIPassParams params = settings;
    params.color_target      = targets->color;
    params.depth_target      = targets->depth;
    params.view              = ctx.view;
    params.scene             = ctx.scene;
    params.time              = ctx.time.total_time;
    if (ctx.render_world && ctx.frame_arena) {
        auto vis                    = ctx.cull()
                                          .sphere(ctx.view.camera_position, std::max(params.max_trace_distance, 32.0f))
                                          .primitives(CullPrimitiveType::MESH)
                                          .execute(ctx.frame_arena);
        params.visible_mesh_indices = vis.mesh_indices;
        params.has_visibility       = true;
    }

    auto data      = pass.add(ctx.builder, params);
    targets->color = data.color_output;
}

void VoxelGIFeature::inspect()
{
    ui::properties([&]() {
        ui::integer("Clipmap Resolution", (int&)settings.clipmap_resolution, 16, 32, 128);
        ui::integer("Cascade Count", (int&)settings.cascade_count, 1, 1, 6);
        ui::number("Base Voxel Size (m)", settings.base_voxel_size, {.speed = 0.05f, .min = 0.05f, .max = 4.0f});
        ui::number("Diffuse Intensity", settings.diffuse_intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Specular Intensity", settings.specular_intensity, {.speed = 0.05f, .min = 0.0f, .max = 5.0f});
        ui::number("Max Trace Distance (m)", settings.max_trace_distance, {.speed = 1.0f, .min = 4.0f, .max = 256.0f});
        ui::number("Normal Offset (voxels)", settings.normal_offset, {.speed = 0.1f, .min = 0.0f, .max = 4.0f});
        ui::integer("Diffuse Cones", (int&)settings.diffuse_cones, 1, 3, 12);
        ui::toggle("Enable Specular", settings.enable_specular);
        ui::toggle("Enable Multi-Bounce", settings.enable_multi_bounce);
    });
}

bool VoxelGIFeature::configure(const TOML& config)
{
    if (auto val = config["enabled"].value<bool>()) {
        enabled = *val;
    }
    if (auto val = config["clipmap_resolution"].value<int64_t>()) {
        settings.clipmap_resolution = static_cast<uint>(std::clamp<int64_t>(*val, 32, 128));
    }
    if (auto val = config["cascade_count"].value<int64_t>()) {
        settings.cascade_count = static_cast<uint>(std::clamp<int64_t>(*val, 1, 6));
    }
    if (auto val = config["base_voxel_size"].value<double>()) {
        settings.base_voxel_size = std::clamp(static_cast<float>(*val), 0.05f, 4.0f);
    }
    if (auto val = config["diffuse_intensity"].value<double>()) {
        settings.diffuse_intensity = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["specular_intensity"].value<double>()) {
        settings.specular_intensity = std::max(0.0f, static_cast<float>(*val));
    }
    if (auto val = config["max_trace_distance"].value<double>()) {
        settings.max_trace_distance = std::clamp(static_cast<float>(*val), 4.0f, 256.0f);
    }
    if (auto val = config["normal_offset"].value<double>()) {
        settings.normal_offset = std::clamp(static_cast<float>(*val), 0.0f, 4.0f);
    }
    if (auto val = config["diffuse_cones"].value<int64_t>()) {
        settings.diffuse_cones = static_cast<uint>(std::clamp<int64_t>(*val, 3, 12));
    }
    if (auto val = config["enable_specular"].value<bool>()) {
        settings.enable_specular = *val;
    }
    if (auto val = config["enable_multi_bounce"].value<bool>()) {
        settings.enable_multi_bounce = *val;
    }
    return true;
}

TOML VoxelGIFeature::serialize() const
{
    TOML tbl;
    tbl.insert_or_assign("enabled", enabled);
    tbl.insert_or_assign("clipmap_resolution", static_cast<int64_t>(settings.clipmap_resolution));
    tbl.insert_or_assign("cascade_count", static_cast<int64_t>(settings.cascade_count));
    tbl.insert_or_assign("base_voxel_size", static_cast<double>(settings.base_voxel_size));
    tbl.insert_or_assign("diffuse_intensity", static_cast<double>(settings.diffuse_intensity));
    tbl.insert_or_assign("specular_intensity", static_cast<double>(settings.specular_intensity));
    tbl.insert_or_assign("max_trace_distance", static_cast<double>(settings.max_trace_distance));
    tbl.insert_or_assign("normal_offset", static_cast<double>(settings.normal_offset));
    tbl.insert_or_assign("diffuse_cones", static_cast<int64_t>(settings.diffuse_cones));
    tbl.insert_or_assign("enable_specular", settings.enable_specular);
    tbl.insert_or_assign("enable_multi_bounce", settings.enable_multi_bounce);
    return tbl;
}
