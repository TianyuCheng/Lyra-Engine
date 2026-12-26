#include <fstream>
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Utilities/GUID.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Scene/SceneManager.h>
#include <Lyra/JobSystem/JobScheduler.h>
#include <Lyra/Scene/SceneManagerImpl.h>
#include <Lyra/Assets/Format/SceneAsset.h>
#include <Lyra/Rendering/ProceduralMesh.h>

using namespace lyra;

static void split_name_index(const String& name, String& out_prefix, uint& out_index)
{
    if (name.size() >= 4 && name.back() == ')') {
        auto open_paren = name.rfind(" (");
        if (open_paren != String::npos && open_paren + 2 < name.size() - 1) {
            bool all_digits = true;
            for (usize i = open_paren + 2; i < name.size() - 1; ++i) {
                if (!std::isdigit(static_cast<unsigned char>(name[i]))) {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits) {
                out_prefix = name.substr(0, open_paren);
                try {
                    out_index = static_cast<uint>(std::stoul(name.substr(open_paren + 2, name.size() - open_paren - 3)));
                    return;
                } catch (const std::exception& e) {
                    spdlog::warn("SceneManager: Failed to parse index in name '{}': {}", name, e.what());
                    out_index = 0;
                }
            }
        }
    }
    out_prefix = name;
    out_index  = 0;
}

String SceneManager::Impl::resolve_unique_name(SceneNode parent, const String& base_name) const
{
    if (base_name.empty()) {
        return "Node";
    }

    SceneNode effective_parent = parent;
    if (effective_parent.entity == entt::null) {
        if (const auto active = get_active()) {
            if (active->root.entity != entt::null) {
                effective_parent = active->root;
            }
        }
    }

    HashSet<String> existing_names;

    if (effective_parent.entity != entt::null && world.registry.valid(effective_parent.entity)) {
        if (auto children = world.registry.try_get<Children>(effective_parent.entity)) {
            for (auto child : children->nodes) {
                if (world.registry.valid(child.entity)) {
                    if (auto name_comp = world.registry.try_get<NodeName>(child.entity)) {
                        existing_names.insert(name_comp->name);
                    }
                }
            }
        }
    } else {
        auto view = world.registry.view<NodeName>();
        for (auto entity : view) {
            if (!world.registry.any_of<Parent>(entity)) {
                existing_names.insert(view.get<NodeName>(entity).name);
            }
        }
    }

    if (existing_names.find(base_name) == existing_names.end()) {
        return base_name;
    }

    String prefix;
    uint   start_index = 0;
    split_name_index(base_name, prefix, start_index);

    uint index = (start_index > 0) ? (start_index + 1) : 1;
    while (true) {
        String candidate = prefix + " (" + std::to_string(index) + ")";
        if (existing_names.find(candidate) == existing_names.end()) {
            return candidate;
        }
        ++index;
    }
}

SceneNode SceneManager::Impl::spawn(ModelAssetHandle model, const SpawnParams& params)
{
    if (!model.valid()) {
        return SceneNode{};
    }

    auto asset = ams.get_asset(model);
    if (!asset) {
        JobScheduler::wait_idle();
        asset = ams.get_asset(model);
    }

    if (!asset) {
        return SceneNode{};
    }

    SpawnParams effective_params = params;
    if (effective_params.name.empty()) {
        if (asset->root < asset->nodes.size() && !asset->nodes[asset->root].name.empty()) {
            effective_params.name = asset->nodes[asset->root].name;
        } else {
            String asset_path = ams.get_path(model.guid);
            if (!asset_path.empty()) {
                auto hash_pos = asset_path.find('#');
                if (hash_pos != String::npos) {
                    asset_path = asset_path.substr(0, hash_pos);
                }
                effective_params.name = Path(asset_path).stem().string();
            }
        }
    }

    return spawn_model_internal(*asset, effective_params);
}

SceneNode SceneManager::Impl::spawn_cube(const SpawnParams& params)
{
    return spawn_primitive(PROCEDURAL_CUBE_GUID, "Cube", params);
}

SceneNode SceneManager::Impl::spawn_sphere(const SpawnParams& params)
{
    return spawn_primitive(PROCEDURAL_SPHERE_GUID, "Sphere", params);
}

SceneNode SceneManager::Impl::spawn_plane(const SpawnParams& params)
{
    return spawn_primitive(PROCEDURAL_PLANE_GUID, "Plane", params);
}

SceneNode SceneManager::Impl::spawn_cylinder(const SpawnParams& params)
{
    return spawn_primitive(PROCEDURAL_CYLINDER_GUID, "Cylinder", params);
}

SceneNode SceneManager::Impl::spawn_icosphere(const SpawnParams& params)
{
    return spawn_primitive(PROCEDURAL_ICOSPHERE_GUID, "Icosphere", params);
}

SceneNode SceneManager::Impl::spawn_primitive(AssetID procedural_guid, const String& default_name, const SpawnParams& params)
{
    String    name   = params.name.empty() ? default_name : params.name;
    SceneNode parent = params.parent;
    if (parent.entity == entt::null) {
        if (const auto active = get_active()) {
            parent = active->root;
        }
    }

    String    unique_name = resolve_unique_name(parent, name);
    Entity    entity      = world.create(unique_name);
    SceneNode node(entity);

    world.translate(node, params.position);
    world.rotate(node, params.rotation);
    world.scale(node, params.scale);

    auto& mesh = world.add_component<Mesh>(node);
    mesh.mesh  = MeshAssetHandle(procedural_guid);

    if (parent.entity != entt::null && parent.entity != entity) {
        world.add_child(parent, node);
    }

    dirty = true;
    hierarchy.update();
    return node;
}

SceneNode SceneManager::Impl::spawn_model_internal(const ModelAsset& model, const SpawnParams& params)
{
    SceneAsset scene = SceneAsset::from_model(model);
    return spawn_scene_internal(scene, params);
}

SceneNode SceneManager::Impl::spawn_scene_internal(const SceneAsset& scene, const SpawnParams& params)
{
    if (scene.nodes.empty()) {
        return SceneNode{};
    }

    Vector<SceneNode> created_nodes(scene.nodes.size());

    // determine unique name for the root node
    String root_name = params.name;
    if (root_name.empty() && scene.root < scene.nodes.size()) {
        root_name = scene.nodes[scene.root].name;
    }
    if (root_name.empty()) {
        root_name = "Node";
    }

    SceneNode target_parent = params.parent;
    if (target_parent.entity == entt::null) {
        if (const auto active = get_active()) {
            if (active->root.entity != entt::null) {
                target_parent = active->root;
            }
        }
    }
    root_name = resolve_unique_name(target_parent, root_name);

    // create entities and populate components
    for (usize i = 0; i < scene.nodes.size(); ++i) {
        const auto& src_node  = scene.nodes[i];
        String      node_name = (i == scene.root) ? root_name : src_node.name;
        Entity      entity    = world.create(node_name);
        created_nodes[i]      = SceneNode(entity);

        // decompose local transform
        Vector3    pos;
        Quaternion rot;
        Vector3    scl;
        decompose_transform(src_node.transform, pos, rot, scl);

        // apply SpawnParams offset to root node
        if (i == scene.root) {
            pos += params.position;
            rot = params.rotation * rot;
            scl *= params.scale;
        }

        world.registry.patch<TransformLocal>(entity, [&](TransformLocal& local) {
            local.position = pos;
            local.rotation = rot;
            local.scale    = scl;
            local.flags.set(TransformFlag::LOCAL_DIRTY);
        });

        // attach mesh component if mesh reference is valid
        if (src_node.mesh.valid()) {
            world.registry.emplace<Mesh>(entity, src_node.mesh, src_node.material);
        }

        // attach camera component if present
        if (src_node.has_camera || src_node.name == "Main Camera") {
            world.registry.emplace_or_replace<Camera>(entity);
        }

        if (src_node.fly_camera) {
            const auto& fc = *src_node.fly_camera;
            world.registry.emplace_or_replace<FlyCamera>(entity,
                FlyCamera{
                    .move_speed       = fc.move_speed,
                    .boost_multiplier = fc.boost_multiplier,
                    .look_sensitivity = fc.look_sensitivity,
                    .move_damping     = fc.move_damping,
                    .look_damping     = fc.look_damping,
                    .yaw              = fc.yaw,
                    .pitch            = fc.pitch,
                    .target_yaw       = fc.target_yaw,
                    .target_pitch     = fc.target_pitch,
                });
        }

        if (src_node.camera_exposure) {
            const auto& ce = *src_node.camera_exposure;
            world.registry.emplace_or_replace<CameraExposure>(entity,
                CameraExposure{
                    .exposure_mode         = static_cast<ExposureMode>(ce.exposure_mode),
                    .aperture              = ce.aperture,
                    .shutter_speed         = ce.shutter_speed,
                    .iso                   = ce.iso,
                    .manual_ev100          = ce.manual_ev100,
                    .exposure_compensation = ce.exposure_compensation,
                    .min_ev                = ce.min_ev,
                    .max_ev                = ce.max_ev,
                    .speed_up              = ce.speed_up,
                    .speed_down            = ce.speed_down,
                    .low_percent           = ce.low_percent,
                    .high_percent          = ce.high_percent,
                });
        }

        if (src_node.directional_light) {
            const auto& dl = *src_node.directional_light;
            world.registry.emplace_or_replace<DirectionalLight>(entity,
                DirectionalLight{
                    .direction = dl.direction,
                    .color     = dl.color,
                    .intensity = dl.intensity,
                    .profile   = dl.profile,
                });
        }

        if (src_node.sun) {
            const auto& sun = *src_node.sun;
            world.registry.emplace_or_replace<Sun>(entity,
                Sun{
                    .angular_radius = sun.angular_radius,
                    .halo_size      = sun.halo_size,
                    .halo_falloff   = sun.halo_falloff,
                    .limb_darkening = sun.limb_darkening,
                });
        }

        // if this node references a model asset prefab, instantiate it as a child
        if (src_node.model.valid()) {
            const auto model_asset = ams.get_asset(src_node.model);
            if (model_asset) {
                SpawnParams sub_params;
                sub_params.parent = created_nodes[i];
                spawn_model_internal(*model_asset, sub_params);
            }
        }
    }

    // establish parent-child hierarchy
    for (usize i = 0; i < scene.nodes.size(); ++i) {
        for (uint child_idx : scene.nodes[i].children) {
            if (child_idx < scene.nodes.size()) {
                world.add_child(created_nodes[i], created_nodes[child_idx]);
            }
        }
    }

    // attach root node to parent if specified, or active scene root
    if (scene.root < scene.nodes.size()) {
        if (params.parent.entity != entt::null) {
            world.add_child(params.parent, created_nodes[scene.root]);
        } else if (const auto active = get_active()) {
            if (active->root.entity != entt::null && active->root.entity != created_nodes[scene.root].entity) {
                world.add_child(active->root, created_nodes[scene.root]);
            }
        }
    }

    dirty = true;

    hierarchy.update();

    return (scene.root < scene.nodes.size()) ? created_nodes[scene.root] : SceneNode{};
}

SceneInstanceID SceneManager::Impl::create(const String& name, SceneTemplate templ)
{
    clear();

    Entity    root_entity = world.create(name);
    SceneNode root_node(root_entity);

    if (templ == SceneTemplate::DEFAULT_3D) {
        // default scene contains one "Main Camera" with FlyCamera controller (at 0, 1, 0 looking along -Z)
        Entity    cam_entity = world.create("Main Camera");
        SceneNode cam_node(cam_entity);
        world.translate(cam_node, {0.0f, 1.0f, 0.0f});
        world.add_component<Camera>(cam_node);
        world.add_component<FlyCamera>(cam_node,
            FlyCamera{
                .pitch        = 0.0f,
                .target_pitch = 0.0f,
            });
        world.add_component<CameraExposure>(cam_node,
            CameraExposure{
                .exposure_mode = ExposureMode::EV_COMPENSATION,
                .manual_ev100  = 13.0f,
            });
        world.add_child(root_node, cam_node);

        // default scene contains one "Sun"
        Entity    sun_entity = world.create("Sun");
        SceneNode sun_node(sun_entity);
        world.rotate(sun_node, {1.0f, 0.0f, 0.0f}, -45.0f);
        world.rotate(sun_node, {0.0f, 1.0f, 0.0f}, 35.0f);
        world.add_component<DirectionalLight>(sun_node,
            DirectionalLight{
                .direction = glm::normalize(Vector3(0.3f, -0.7f, 0.4f)),
                .color     = Vector3(1.0f, 0.98f, 0.95f),
                .intensity = 110000.0f,
            });
        world.add_component<Sun>(sun_node,
            Sun{
                .angular_radius = 0.004675f,
                .halo_size      = 10.0f,
                .halo_falloff   = 80.0f,
                .limb_darkening = 0.6f,
            });
        world.add_child(root_node, sun_node);
    }

    SceneInstanceID id = next_instance_id++;
    SceneInstance   instance;
    instance.id        = id;
    instance.name      = name;
    instance.root      = root_node;
    instance.is_active = true;

    instances[id]      = instance;
    active_instance_id = id;
    dirty              = false;

    hierarchy.update();

    for (auto& cb : loaded_callbacks) {
        cb(id);
    }

    return id;
}

Result<SceneInstanceID> SceneManager::Impl::load(SceneAssetHandle handle, LoadMode mode)
{
    return load(handle, SpawnParams{}, mode);
}

Result<SceneInstanceID> SceneManager::Impl::load(SceneAssetHandle handle, const SpawnParams& params, LoadMode mode)
{
    if (!handle.valid()) {
        return make_unexpected("Invalid scene asset handle");
    }

    auto asset = ams.get_asset(handle);
    if (!asset) {
        JobScheduler::wait_idle();
        asset = ams.get_asset(handle);
    }
    if (!asset) {
        return make_unexpected("Scene asset not loaded or unavailable for handle " + std::to_string(handle.guid));
    }

    if (mode == LoadMode::SINGLE) {
        clear();
    }

    SceneNode root = spawn_scene_internal(*asset, params);
    if (root.entity == entt::null) {
        return make_unexpected("Failed to spawn scene hierarchy");
    }

    SceneInstanceID id = next_instance_id++;
    SceneInstance   instance;
    instance.id        = id;
    instance.handle    = handle;
    instance.root      = root;
    instance.is_active = (mode == LoadMode::SINGLE);

    if (mode == LoadMode::SINGLE) {
        if (active_instance_id != INVALID_SCENE_INSTANCE) {
            auto old_it = instances.find(active_instance_id);
            if (old_it != instances.end()) {
                old_it->second.is_active = false;
            }
        }
        active_instance_id = id;
    }

    instances[id] = instance;

    hierarchy.update();

    for (auto& cb : loaded_callbacks) {
        cb(id);
    }

    return id;
}

Result<SceneInstanceID> SceneManager::Impl::load(const Path& path, LoadMode mode)
{
    auto [full_path, vpath] = ams.resolve_asset_path(path);

    // Check mounted registry first so packed/VFS scenes load without loose source files.
    AssetID guid = 0;
    if (!vpath.empty()) {
        guid = ams.get_guid(vpath.generic_string().c_str());
    }
    if (guid == 0) {
        guid = ams.get_guid(path.generic_string().c_str());
    }

    if (guid == 0) {
        if (full_path.empty() || !fs::exists(full_path)) {
            return make_unexpected("Scene path does not exist: " + path.string());
        }

        // check for .import file to read GUID in authoring mode
        Path import_path = full_path.string() + ".import";
        if (fs::exists(import_path)) {
            std::ifstream f(import_path);
            if (f.is_open()) {
                try {
                    JSON meta = JSON::parse(f);
                    if (meta.contains("guid")) {
                        guid = meta["guid"].get<AssetID>();
                    }
                } catch (...) {
                }
            }
        }

        if (guid == 0) {
            guid = random_guid();
            JSON meta;
            meta["guid"] = guid;
            meta["type"] = to_string(SceneAsset::type);

            std::ofstream f(import_path);
            if (f.is_open()) {
                f << meta.dump(4);
                f.close();
            }
        }

        ams.register_asset_entry(guid, vpath, SceneAsset::type);
    }

    auto handle_res = ams.load_asset<SceneAsset>(guid);
    if (!handle_res) {
        return make_unexpected("Failed to load scene asset: " + handle_res.error());
    }
    SceneAssetHandle handle = *handle_res;

    JobScheduler::wait_idle();

    int timeout = 100;
    while (ams.get_asset(handle) == nullptr && timeout-- > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }

    auto id_res = load(handle, mode);
    ams.unload_asset(handle);
    if (!id_res) {
        return id_res;
    }
    SceneInstanceID id = *id_res;

    auto it = instances.find(id);
    if (it != instances.end()) {
        it->second.path = vpath;
        it->second.name = vpath.stem().string();
    }
    if (mode == LoadMode::SINGLE) {
        dirty = false;
    }

    return id;
}

Result<void> SceneManager::Impl::unload(SceneInstanceID instance_id)
{
    auto it = instances.find(instance_id);
    if (it == instances.end()) {
        return make_unexpected("Scene instance " + std::to_string(instance_id) + " not found");
    }

    // destroy the root node and all its descendants
    world.destroy_tree(it->second.root);

    if (active_instance_id == instance_id) {
        active_instance_id = INVALID_SCENE_INSTANCE;
    }

    for (auto& cb : unloaded_callbacks) {
        cb(instance_id);
    }

    instances.erase(it);
    return {};
}

void SceneManager::Impl::clear()
{
    // collect all root entities that are not marked DontDestroyOnLoad
    Vector<Entity> roots_to_destroy;
    for (auto entity : world.registry.view<TransformLocal>()) {
        if (world.registry.any_of<DontDestroyOnLoad>(entity)) {
            continue;
        }

        auto parent = world.registry.try_get<Parent>(entity);
        if (!parent || parent->node.entity == entt::null || !world.registry.valid(parent->node.entity)) {
            roots_to_destroy.push_back(entity);
        }
    }

    for (auto root_entity : roots_to_destroy) {
        world.destroy_tree(SceneNode(root_entity));
    }

    instances.clear();
    active_instance_id = INVALID_SCENE_INSTANCE;

    hierarchy.update();
}

SceneAsset SceneManager::Impl::serialize() const
{
    SceneAsset scene;

    HashMap<Entity, uint> entity_to_index;

    // collect all nodes in traversal order from scene tree roots
    auto collect_node = [&](auto& self, SceneTree::NodeIndex node_idx) -> uint {
        if (node_idx == SceneTree::INVALID_NODE) return static_cast<uint>(-1);

        const auto& tree_node = hierarchy.at(node_idx);
        Entity      entity    = tree_node.entity;

        uint scene_node_idx     = static_cast<uint>(scene.nodes.size());
        entity_to_index[entity] = scene_node_idx;

        SceneAsset::Node sn;

        // node name
        if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
            sn.name = name_comp->name;
        } else {
            sn.name = "node_" + std::to_string(scene_node_idx);
        }

        // transform
        if (auto local = world.registry.try_get<TransformLocal>(entity)) {
            Matrix4x4 scale       = glm::scale(Matrix4x4(1.0f), local->scale);
            Matrix4x4 rotation    = glm::mat4_cast(local->rotation);
            Matrix4x4 translation = glm::translate(Matrix4x4(1.0f), local->position);
            sn.transform          = translation * rotation * scale;
        }

        // mesh component
        if (auto mesh_comp = world.registry.try_get<Mesh>(entity)) {
            sn.mesh     = mesh_comp->mesh;
            sn.material = mesh_comp->material;
        }

        // camera component
        if (world.registry.any_of<Camera>(entity)) {
            sn.has_camera = true;
        }

        if (auto fc = world.registry.try_get<FlyCamera>(entity)) {
            sn.fly_camera = SceneAsset::FlyCameraData{
                .move_speed       = fc->move_speed,
                .boost_multiplier = fc->boost_multiplier,
                .look_sensitivity = fc->look_sensitivity,
                .move_damping     = fc->move_damping,
                .look_damping     = fc->look_damping,
                .yaw              = fc->yaw,
                .pitch            = fc->pitch,
                .target_yaw       = fc->target_yaw,
                .target_pitch     = fc->target_pitch,
            };
        }

        if (auto ce = world.registry.try_get<CameraExposure>(entity)) {
            sn.camera_exposure = SceneAsset::CameraExposureData{
                .exposure_mode         = static_cast<uint>(ce->exposure_mode),
                .aperture              = ce->aperture,
                .shutter_speed         = ce->shutter_speed,
                .iso                   = ce->iso,
                .manual_ev100          = ce->manual_ev100,
                .exposure_compensation = ce->exposure_compensation,
                .min_ev                = ce->min_ev,
                .max_ev                = ce->max_ev,
                .speed_up              = ce->speed_up,
                .speed_down            = ce->speed_down,
                .low_percent           = ce->low_percent,
                .high_percent          = ce->high_percent,
            };
        }

        if (auto dl = world.registry.try_get<DirectionalLight>(entity)) {
            sn.directional_light = SceneAsset::DirectionalLightData{
                .direction = dl->direction,
                .color     = dl->color,
                .intensity = dl->intensity,
                .profile   = dl->profile,
            };
        }

        if (auto sun = world.registry.try_get<Sun>(entity)) {
            sn.sun = SceneAsset::SunData{
                .angular_radius = sun->angular_radius,
                .halo_size      = sun->halo_size,
                .halo_falloff   = sun->halo_falloff,
                .limb_darkening = sun->limb_darkening,
            };
        }

        scene.nodes.push_back(sn);

        // traverse children
        auto child_idx = tree_node.first_child;
        while (child_idx != SceneTree::INVALID_NODE) {
            uint child_scene_idx = self(self, child_idx);
            if (child_scene_idx != static_cast<uint>(-1)) {
                scene.nodes[scene_node_idx].children.push_back(child_scene_idx);
            }
            child_idx = hierarchy.at(child_idx).next_sibling;
        }

        return scene_node_idx;
    };

    if (hierarchy.size() > 0) {
        // use active instance root if available, otherwise first root
        SceneTree::NodeIndex root_tree_idx = SceneTree::INVALID_NODE;
        const auto           active        = get_active();
        if (active && active->root.entity != entt::null) {
            root_tree_idx = hierarchy.find_node(active->root.entity);
        }

        if (root_tree_idx != SceneTree::INVALID_NODE) {
            scene.root = collect_node(collect_node, root_tree_idx);
        } else {
            for (auto root_idx : hierarchy) {
                scene.root = collect_node(collect_node, root_idx);
                break; // serialize first root as main root
            }
        }
    }

    return scene;
}

Result<void> SceneManager::Impl::save(const Path& path)
{
    auto [full_path, vpath] = ams.resolve_asset_path(path);
    if (full_path.empty()) {
        return make_unexpected("Cannot save scene to empty or invalid path: " + path.string());
    }

    SceneAsset scene = serialize();

    // Warn before saving if entities carry components that SceneManager does not persist yet.
    const HashSet<entt::id_type> supported_components = {
        entt::type_id<NodeName>().hash(),
        entt::type_id<Parent>().hash(),
        entt::type_id<Children>().hash(),
        entt::type_id<TransformLocal>().hash(),
        entt::type_id<TransformWorld>().hash(),
        entt::type_id<Mesh>().hash(),
        entt::type_id<Camera>().hash(),
        entt::type_id<FlyCamera>().hash(),
        entt::type_id<CameraExposure>().hash(),
        entt::type_id<DirectionalLight>().hash(),
        entt::type_id<Sun>().hash(),
        entt::type_id<DontDestroyOnLoad>().hash(),
    };
    for (auto&& [type_id, pool] : world.registry.storage()) {
        if (pool.empty() || supported_components.contains(type_id)) {
            continue;
        }
        spdlog::warn(
            "SceneManager::save('{}'): component type '{}' ({} entity/entities) is not persisted by SceneAsset and will be omitted on save.",
            path.string(),
            pool.info().name(),
            pool.size());
    }

    if (full_path.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(full_path.parent_path(), ec);
    }

    auto save_res = ams.save_asset(scene, full_path.c_str());
    if (!save_res) {
        return make_unexpected("Failed to save scene asset: " + save_res.error());
    }

    // write or verify .import metadata next to the scene file
    Path    import_path = full_path.string() + ".import";
    AssetID guid        = 0;
    if (fs::exists(import_path)) {
        std::ifstream f(import_path);
        if (f.is_open()) {
            try {
                JSON meta = JSON::parse(f);
                if (meta.contains("guid")) {
                    guid = meta["guid"].get<AssetID>();
                }
            } catch (...) {
            }
        }
    }

    if (guid == 0) {
        guid = random_guid();
        JSON meta;
        meta["guid"] = guid;
        meta["type"] = to_string(SceneAsset::type);

        std::ofstream f(import_path);
        if (f.is_open()) {
            f << meta.dump(4);
            f.close();
        }
    }

    ams.register_asset_entry(guid, vpath, SceneAsset::type);

    if (active_instance_id != INVALID_SCENE_INSTANCE) {
        auto it = instances.find(active_instance_id);
        if (it != instances.end()) {
            it->second.path   = vpath;
            it->second.name   = vpath.stem().string();
            it->second.handle = SceneAssetHandle(guid);
        }
    }

    dirty = false;
    return {};
}

Result<void> SceneManager::Impl::save_active()
{
    const auto active = get_active();
    if (!active || active->path.empty()) {
        return make_unexpected("No active scene or active scene has no path");
    }
    return save(active->path);
}

const SceneInstance* SceneManager::Impl::get_active() const
{
    if (active_instance_id == INVALID_SCENE_INSTANCE) {
        return nullptr;
    }
    return get_instance(active_instance_id);
}

String SceneManager::Impl::get_active_name() const
{
    const auto active = get_active();
    return active ? active->name : "";
}

Path SceneManager::Impl::get_active_path() const
{
    const auto active = get_active();
    return active ? active->path : Path{};
}

const SceneInstance* SceneManager::Impl::get_instance(SceneInstanceID id) const
{
    auto it = instances.find(id);
    return (it != instances.end()) ? &it->second : nullptr;
}

void SceneManager::Impl::update()
{
    // update scene tree world transforms
    hierarchy.update();
}
