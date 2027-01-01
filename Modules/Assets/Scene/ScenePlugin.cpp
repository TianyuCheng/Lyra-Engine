#include <fstream>

// library headers
#include <Lyra/Assets.hpp>
#include <Lyra/Utilities.hpp>
#include <Lyra/FileSystem.hpp>

// third-party
#include <tinyusdz.hh>
#include <usda-reader.hh>
#include <stream-reader.hh>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("Scene", LogLevel::trace);
    return logger;
}

static uint extract_scene_nodes(SceneAsset& scene, const tinyusdz::Prim& prim)
{
    const tinyusdz::Xform* xform = prim.as<tinyusdz::Xform>();
    if (!xform) {
        for (const auto& child : prim.children()) {
            extract_scene_nodes(scene, child);
        }
        return 0;
    }

    SceneAsset::Node node;
    node.name = prim.element_name();

    for (const auto& [prop_name, prop] : xform->props) {
        if (!prop.is_attribute()) continue;
        const auto& attr = prop.get_attribute();

        if (prop_name == "lyra:name") {
            String s;
            if (attr.get_value(&s)) node.name = s;
        } else if (prop_name == "lyra:model") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                try {
                    node.model = ModelAssetHandle(std::stoull(s));
                } catch (...) {
                }
            }
        } else if (prop_name == "lyra:mesh") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                try {
                    node.mesh     = MeshAssetHandle(std::stoull(s));
                    node.has_mesh = true;
                } catch (...) {
                }
            }
        } else if (prop_name == "lyra:has_mesh") {
            String s;
            if (attr.get_value(&s) && s == "1") {
                node.has_mesh = true;
            }
        } else if (prop_name == "lyra:material") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                try {
                    node.material = MaterialAssetHandle(std::stoull(s));
                } catch (...) {
                }
            }
        } else if (prop_name == "lyra:mesh_flags") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream iss(s);
                uint               forms = 1u;
                int                cast  = 1;
                if (iss >> forms >> cast) {
                    node.mesh_preferred_forms = forms;
                    node.mesh_cast_shadows    = (cast != 0);
                }
            }
        } else if (prop_name == "lyra:camera") {
            String s;
            if (attr.get_value(&s) && s == "1") {
                node.has_camera = true;
            }
        } else if (prop_name == "lyra:camera_data") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream     iss(s);
                SceneAsset::CameraData cam{};
                int                    active_flag = 1;
                if (iss >> cam.type >> cam.fov >> cam.size >> cam.aspect >> cam.near_plane >> cam.far_plane >> cam.priority >> active_flag) {
                    cam.active      = (active_flag != 0);
                    node.camera     = cam;
                    node.has_camera = true;
                }
            }
        } else if (prop_name == "lyra:fly_camera") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream        iss(s);
                SceneAsset::FlyCameraData fc{};
                if (iss >> fc.move_speed >> fc.boost_multiplier >> fc.look_sensitivity >> fc.move_damping >> fc.look_damping >> fc.yaw >> fc.pitch >> fc.target_yaw >> fc.target_pitch) {
                    node.fly_camera = fc;
                }
            }
        } else if (prop_name == "lyra:camera_exposure") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream             iss(s);
                SceneAsset::CameraExposureData ce{};
                if (iss >> ce.exposure_mode >> ce.aperture >> ce.shutter_speed >> ce.iso >> ce.manual_ev100 >> ce.exposure_compensation >> ce.min_ev >> ce.max_ev >> ce.speed_up >> ce.speed_down >> ce.low_percent >> ce.high_percent) {
                    node.camera_exposure = ce;
                }
            }
        } else if (prop_name == "lyra:directional_light") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream               iss(s);
                SceneAsset::DirectionalLightData dl{};
                if (iss >> dl.direction.x >> dl.direction.y >> dl.direction.z >> dl.color.x >> dl.color.y >> dl.color.z >> dl.intensity >> dl.profile) {
                    node.directional_light = dl;
                }
            }
        } else if (prop_name == "lyra:point_light") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream         iss(s);
                SceneAsset::PointLightData pl{};
                if (iss >> pl.position.x >> pl.position.y >> pl.position.z >> pl.color.x >> pl.color.y >> pl.color.z >> pl.direction.x >> pl.direction.y >> pl.direction.z >> pl.falloff >> pl.intensity >> pl.profile) {
                    node.point_light = pl;
                }
            }
        } else if (prop_name == "lyra:spot_light") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream        iss(s);
                SceneAsset::SpotLightData sl{};
                if (iss >> sl.position.x >> sl.position.y >> sl.position.z >> sl.color.x >> sl.color.y >> sl.color.z >> sl.direction.x >> sl.direction.y >> sl.direction.z >> sl.angle.x >> sl.angle.y >> sl.falloff >> sl.intensity >> sl.profile) {
                    node.spot_light = sl;
                }
            }
        } else if (prop_name == "lyra:sky_light") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream       iss(s);
                SceneAsset::SkyLightData sky{};
                if (iss >> sky.intensity >> sky.color.x >> sky.color.y >> sky.color.z) {
                    for (usize k = 0; k < 9; ++k) {
                        if (!(iss >> sky.sh9[k].x >> sky.sh9[k].y >> sky.sh9[k].z >> sky.sh9[k].w)) {
                            sky.sh9[k] = Vector4(0.0f);
                            break;
                        }
                    }
                    node.sky_light = sky;
                }
            }
        } else if (prop_name == "lyra:sun") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream  iss(s);
                SceneAsset::SunData sun{};
                if (iss >> sun.angular_radius >> sun.halo_size >> sun.halo_falloff >> sun.limb_darkening) {
                    node.sun = sun;
                }
            }
        } else if (prop_name == "lyra:volume_medium") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream           iss(s);
                SceneAsset::VolumeMediumData vm{};
                if (iss >> vm.shape >> vm.extents.x >> vm.extents.y >> vm.extents.z >> vm.albedo.x >> vm.albedo.y >> vm.albedo.z >> vm.density >> vm.anisotropy >> vm.emission.x >> vm.emission.y >> vm.emission.z >> vm.height_falloff >> vm.base_height >> vm.edge_falloff) {
                    node.volume_medium = vm;
                }
            }
        } else if (prop_name == "lyra:cloudscape") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream         iss(s);
                SceneAsset::CloudscapeData cs{};
                if (iss >> cs.bottom_altitude >> cs.top_altitude >> cs.coverage >> cs.density_scale >> cs.cloud_type >> cs.shape_scale >> cs.detail_scale >> cs.detail_strength >> cs.curl_strength >> cs.wind_direction.x >> cs.wind_direction.y >> cs.wind_direction.z >> cs.wind_speed >> cs.height_shear >> cs.multi_scatter_boost >> cs.powder_scale >> cs.phase_g_forward >> cs.phase_g_backward >> cs.phase_blend >> cs.horizon_fade_distance >> cs.aerial_perspective >> cs.max_steps) {
                    node.cloudscape = cs;
                }
            }
        } else if (prop_name.starts_with("lyra:field:") || prop_name.starts_with("lyra:asset:")) {
            String value;
            if (attr.get_value(&value)) node.component_fields.emplace(prop_name, value);
        } else if (prop_name == "lyra:disabled_components") {
            String s;
            if (attr.get_value(&s) && !s.empty()) {
                std::istringstream iss(s);
                String             token;
                while (iss >> token) {
                    node.disabled_components.push_back(token);
                }
            }
        }
    }

    bool                      reset_xform = false;
    tinyusdz::value::matrix4d m           = tinyusdz::GetLocalTransform(prim, &reset_xform);
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            node.transform[r][c] = static_cast<float>(m.m[r][c]);
        }
    }

    uint node_idx = static_cast<uint>(scene.nodes.size());
    scene.nodes.push_back(node);

    for (const auto& child : prim.children()) {
        const tinyusdz::Xform* child_xform = child.as<tinyusdz::Xform>();
        if (child_xform) {
            uint child_idx = extract_scene_nodes(scene, child);
            scene.nodes[node_idx].children.push_back(child_idx);
        }
    }

    return node_idx;
}

static void* load_scene_asset(FileLoader* loader, FSPath path)
{
    auto content = loader->read<char>(path);
    if (!content || content->empty()) {
        get_logger()->error("failed to read scene file: {}", path);
        return nullptr;
    }

    tinyusdz::StreamReader sr(
        reinterpret_cast<const uint8_t*>(content->data()),
        content->size(),
        false);

    tinyusdz::usda::USDAReader reader(&sr);
    if (!reader.read() || !reader.reconstruct_stage()) {
        get_logger()->error("failed to parse .scene USDA at {}: {}", path, reader.get_error());
        return nullptr;
    }

    const tinyusdz::Stage& stage = reader.get_stage();
    auto                   asset = new SceneAsset();

    for (const auto& root_prim : stage.root_prims()) {
        extract_scene_nodes(*asset, root_prim);
    }

    return asset;
}

static void unload_scene_asset(void* asset)
{
    delete reinterpret_cast<SceneAsset*>(asset);
}

static uint get_scene_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".scene";
    }
    return 1;
}

static bool save_scene_asset(const void* raw_asset, OSPath path)
{
    auto asset = reinterpret_cast<const SceneAsset*>(raw_asset);
    if (!asset) return false;

    std::ofstream file(path);
    if (!file.is_open()) return false;

    String default_prim = asset->nodes.empty() ? "node_0" : ("node_" + std::to_string(asset->root));
    file << "#usda 1.0\n"
         << "(\n"
         << "    defaultPrim = \"" << default_prim << "\"\n"
         << "    customLayerData = {\n"
         << "        string lyra_version = \"" << asset->version << "\"\n"
         << "        string lyra_root = \"" << asset->root << "\"\n"
         << "    }\n"
         << ")\n\n";

    std::function<void(uint, int)> write_node = [&](uint idx, int indent) {
        if (idx >= asset->nodes.size()) return;
        const auto& node = asset->nodes[idx];
        String      pad(indent * 4, ' ');
        String      child_pad((indent + 1) * 4, ' ');

        String prim_name = "node_" + std::to_string(idx);

        file << pad << "def Xform \"" << prim_name << "\"\n"
             << pad << "{\n"
             << child_pad << "custom string lyra:name = \"" << node.name << "\"\n";
        if (node.model.valid())
            file << child_pad << "custom string lyra:model = \"" << std::to_string(node.model.guid) << "\"\n";
        if (node.has_mesh || node.mesh.valid()) {
            file << child_pad << "custom string lyra:has_mesh = \"1\"\n";
            if (node.mesh.valid())
                file << child_pad << "custom string lyra:mesh = \"" << std::to_string(node.mesh.guid) << "\"\n";
            file << child_pad << "custom string lyra:mesh_flags = \""
                 << node.mesh_preferred_forms << " " << (node.mesh_cast_shadows ? 1 : 0) << "\"\n";
        }
        if (node.material.valid())
            file << child_pad << "custom string lyra:material = \"" << std::to_string(node.material.guid) << "\"\n";
        if (node.has_camera || node.camera.has_value())
            file << child_pad << "custom string lyra:camera = \"1\"\n";
        if (node.camera) {
            const auto& cam = *node.camera;
            file << child_pad << "custom string lyra:camera_data = \""
                 << cam.type << " " << cam.fov << " " << cam.size << " " << cam.aspect << " "
                 << cam.near_plane << " " << cam.far_plane << " " << cam.priority << " "
                 << (cam.active ? 1 : 0) << "\"\n";
        }
        if (node.fly_camera) {
            const auto& fc = *node.fly_camera;
            file << child_pad << "custom string lyra:fly_camera = \""
                 << fc.move_speed << " " << fc.boost_multiplier << " " << fc.look_sensitivity << " "
                 << fc.move_damping << " " << fc.look_damping << " " << fc.yaw << " "
                 << fc.pitch << " " << fc.target_yaw << " " << fc.target_pitch << "\"\n";
        }
        if (node.camera_exposure) {
            const auto& ce = *node.camera_exposure;
            file << child_pad << "custom string lyra:camera_exposure = \""
                 << ce.exposure_mode << " " << ce.aperture << " " << ce.shutter_speed << " "
                 << ce.iso << " " << ce.manual_ev100 << " " << ce.exposure_compensation << " "
                 << ce.min_ev << " " << ce.max_ev << " " << ce.speed_up << " "
                 << ce.speed_down << " " << ce.low_percent << " " << ce.high_percent << "\"\n";
        }
        if (node.directional_light) {
            const auto& dl = *node.directional_light;
            file << child_pad << "custom string lyra:directional_light = \""
                 << dl.direction.x << " " << dl.direction.y << " " << dl.direction.z << " "
                 << dl.color.x << " " << dl.color.y << " " << dl.color.z << " "
                 << dl.intensity << " " << dl.profile << "\"\n";
        }
        if (node.point_light) {
            const auto& pl = *node.point_light;
            file << child_pad << "custom string lyra:point_light = \""
                 << pl.position.x << " " << pl.position.y << " " << pl.position.z << " "
                 << pl.color.x << " " << pl.color.y << " " << pl.color.z << " "
                 << pl.direction.x << " " << pl.direction.y << " " << pl.direction.z << " "
                 << pl.falloff << " " << pl.intensity << " " << pl.profile << "\"\n";
        }
        if (node.spot_light) {
            const auto& sl = *node.spot_light;
            file << child_pad << "custom string lyra:spot_light = \""
                 << sl.position.x << " " << sl.position.y << " " << sl.position.z << " "
                 << sl.color.x << " " << sl.color.y << " " << sl.color.z << " "
                 << sl.direction.x << " " << sl.direction.y << " " << sl.direction.z << " "
                 << sl.angle.x << " " << sl.angle.y << " "
                 << sl.falloff << " " << sl.intensity << " " << sl.profile << "\"\n";
        }
        if (node.sky_light) {
            const auto& sky = *node.sky_light;
            file << child_pad << "custom string lyra:sky_light = \""
                 << sky.intensity << " " << sky.color.x << " " << sky.color.y << " " << sky.color.z;
            for (usize k = 0; k < 9; ++k) {
                file << " " << sky.sh9[k].x << " " << sky.sh9[k].y << " " << sky.sh9[k].z << " " << sky.sh9[k].w;
            }
            file << "\"\n";
        }
        if (node.sun) {
            const auto& sun = *node.sun;
            file << child_pad << "custom string lyra:sun = \""
                 << sun.angular_radius << " " << sun.halo_size << " "
                 << sun.halo_falloff << " " << sun.limb_darkening << "\"\n";
        }
        if (node.volume_medium) {
            const auto& vm = *node.volume_medium;
            file << child_pad << "custom string lyra:volume_medium = \""
                 << vm.shape << " "
                 << vm.extents.x << " " << vm.extents.y << " " << vm.extents.z << " "
                 << vm.albedo.x << " " << vm.albedo.y << " " << vm.albedo.z << " "
                 << vm.density << " " << vm.anisotropy << " "
                 << vm.emission.x << " " << vm.emission.y << " " << vm.emission.z << " "
                 << vm.height_falloff << " " << vm.base_height << " " << vm.edge_falloff << "\"\n";
        }
        if (node.cloudscape) {
            const auto& cs = *node.cloudscape;
            file << child_pad << "custom string lyra:cloudscape = \""
                 << cs.bottom_altitude << " " << cs.top_altitude << " " << cs.coverage << " "
                 << cs.density_scale << " " << cs.cloud_type << " " << cs.shape_scale << " "
                 << cs.detail_scale << " " << cs.detail_strength << " " << cs.curl_strength << " "
                 << cs.wind_direction.x << " " << cs.wind_direction.y << " " << cs.wind_direction.z << " "
                 << cs.wind_speed << " " << cs.height_shear << " " << cs.multi_scatter_boost << " "
                 << cs.powder_scale << " " << cs.phase_g_forward << " " << cs.phase_g_backward << " "
                 << cs.phase_blend << " " << cs.horizon_fade_distance << " " << cs.aerial_perspective << " "
                 << cs.max_steps << "\"\n";
        }
        for (const auto& [name, value] : node.component_fields) {
            if (name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_:") != String::npos ||
                value.find_first_not_of("0123456789+-.eE ") != String::npos) continue;
            file << child_pad << "custom string " << name << " = \"" << value << "\"\n";
        }
        if (!node.disabled_components.empty()) {
            file << child_pad << "custom string lyra:disabled_components = \"";
            for (usize k = 0; k < node.disabled_components.size(); ++k) {
                if (k > 0) file << " ";
                file << node.disabled_components[k];
            }
            file << "\"\n";
        }
        file << child_pad << "matrix4d xformOp:transform = ( ";
        for (int r = 0; r < 4; ++r) {
            file << "(";
            for (int c = 0; c < 4; ++c) {
                file << node.transform[r][c];
                if (c < 3) file << ", ";
            }
            file << ")";
            if (r < 3) file << ", ";
        }
        file << " )\n"
             << child_pad << "uniform token[] xformOpOrder = [\"xformOp:transform\"]\n";

        for (uint child_idx : node.children) {
            file << "\n";
            write_node(child_idx, indent + 1);
        }
        file << pad << "}\n";
    };

    if (!asset->nodes.empty()) {
        write_node(asset->root, 0);
    }

    file.close();
    return !file.fail();
}

namespace lyra::scene::loader
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_SCENE_VERBOSITY"));
    }

    void cleanup()
    {
    }

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.load                     = load_scene_asset;
        api.unload                   = unload_scene_asset;
        api.get_supported_extensions = get_scene_extensions;
        return api;
    }
} // namespace lyra::scene::loader

namespace lyra::scene::saver
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetSaverAPI create()
    {
        auto api                     = AssetSaverAPI{};
        api.configure                = nullptr;
        api.save                     = save_scene_asset;
        api.get_supported_extensions = get_scene_extensions;
        return api;
    }
} // namespace lyra::scene::saver
