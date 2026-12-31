#include <fstream>

#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "PlaySession.h"
#include "EditorActions.h"
#include "Panels/SceneView.h"
#include "Panels/HierarchyView.h"

using namespace lyra;

static String get_entity_display_name(const World& world, Entity entity)
{
    if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
        return name_comp->name;
    }
    return "Entity";
}

static bool has_component_snapshot(const Vector<ComponentSnapshot>& comps, StringView type_name)
{
    for (const auto& c : comps) {
        if (c.type_name == type_name) {
            return true;
        }
    }
    return false;
}

static const ComponentDescriptor* find_component_descriptor(const ScriptLayer* scripting, StringView type_name)
{
    if (!scripting) {
        return nullptr;
    }
    for (const auto& desc : scripting->get_components()) {
        if (desc.name && StringView(desc.name) == type_name) {
            return &desc;
        }
    }
    return nullptr;
}

template <typename T>
static void capture_fallback_component(const World& world, Entity entity, CString type_name, Vector<ComponentSnapshot>& out)
{
    if (has_component_snapshot(out, type_name)) {
        return;
    }
    if (auto comp = world.registry.try_get<T>(entity)) {
        out.push_back(ComponentSnapshot{
            .type_name = type_name,
            .data      = make_ref<T>(*comp),
        });
    }
}

template <typename T>
static bool restore_fallback_component(World& world, Entity entity, const ComponentSnapshot& snap, CString type_name)
{
    if (snap.type_name != type_name || !snap.data) {
        return false;
    }
    world.registry.emplace_or_replace<T>(entity, *static_cast<const T*>(snap.data.get()));
    return true;
}

static EntityClipboardNode capture_subtree(const World& world, Entity entity, const ScriptLayer* scripting, EditorTruth* truth = nullptr)
{
    EntityClipboardNode node;
    node.truth_id = truth ? truth->id_of(entity) : INVALID_TRUTH_ID;
    node.name     = get_entity_display_name(world, entity);

    if (scripting) {
        for (const auto& desc : scripting->get_components()) {
            if (!desc.name || !desc.has_component || !desc.snapshot) {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity))) {
                if (auto data = desc.snapshot(world, SceneNode(entity))) {
                    bool disabled = desc.is_disabled ? desc.is_disabled(world, SceneNode(entity)) : false;
                    node.components.push_back(ComponentSnapshot{
                        .type_name = desc.name,
                        .data      = std::move(data),
                        .disabled  = disabled,
                    });
                }
            }
        }
    }

    // fallback snapshots if ScriptLayer is absent
    capture_fallback_component<TransformLocal>(world, entity, "TransformLocal", node.components);
    capture_fallback_component<Camera>(world, entity, "Camera", node.components);
    capture_fallback_component<CameraExposure>(world, entity, "CameraExposure", node.components);
    capture_fallback_component<FlyCamera>(world, entity, "FlyCamera", node.components);
    capture_fallback_component<OrbitCamera>(world, entity, "OrbitCamera", node.components);
    capture_fallback_component<PointLight>(world, entity, "PointLight", node.components);
    capture_fallback_component<SpotLight>(world, entity, "SpotLight", node.components);
    capture_fallback_component<DirectionalLight>(world, entity, "DirectionalLight", node.components);
    capture_fallback_component<Sun>(world, entity, "Sun", node.components);
    capture_fallback_component<Mesh>(world, entity, "Mesh", node.components);

    if (auto children = world.registry.try_get<Children>(entity)) {
        for (auto child : children->nodes) {
            if (child.entity != entt::null && world.registry.valid(child.entity)) {
                node.children.push_back(capture_subtree(world, child.entity, scripting, truth));
            }
        }
    }

    return node;
}

static Entity instantiate_subtree(
    World&                     world,
    const EntityClipboardNode& clip,
    SceneNode                  parent,
    SceneManager*              scene_mgr,
    const ScriptLayer*         scripting,
    bool                       make_unique_name,
    EditorTruth*               truth = nullptr)
{
    String name = clip.name.empty() ? String("Node") : clip.name;
    if (make_unique_name) {
        name = scene_mgr ? scene_mgr->resolve_unique_name(parent, name) : (name + " (Copy)");
    }

    Entity entity = world.create(name);
    if (truth && clip.truth_id != INVALID_TRUTH_ID) {
        truth->rebind_entity(clip.truth_id, entity);
    }

    for (const auto& comp : clip.components) {
        if (!comp.data) {
            continue;
        }
        if (auto desc = find_component_descriptor(scripting, comp.type_name); desc && desc->restore) {
            desc->restore(world, SceneNode(entity), comp.data);
            if (desc->set_disabled) {
                desc->set_disabled(world, SceneNode(entity), comp.disabled);
            }
            continue;
        }

        if (restore_fallback_component<TransformLocal>(world, entity, comp, "TransformLocal")) continue;
        if (restore_fallback_component<Camera>(world, entity, comp, "Camera")) continue;
        if (restore_fallback_component<CameraExposure>(world, entity, comp, "CameraExposure")) continue;
        if (restore_fallback_component<FlyCamera>(world, entity, comp, "FlyCamera")) continue;
        if (restore_fallback_component<OrbitCamera>(world, entity, comp, "OrbitCamera")) continue;
        if (restore_fallback_component<PointLight>(world, entity, comp, "PointLight")) continue;
        if (restore_fallback_component<SpotLight>(world, entity, comp, "SpotLight")) continue;
        if (restore_fallback_component<DirectionalLight>(world, entity, comp, "DirectionalLight")) continue;
        if (restore_fallback_component<Sun>(world, entity, comp, "Sun")) continue;
        (void)restore_fallback_component<Mesh>(world, entity, comp, "Mesh");
    }

    if (auto xform = world.registry.try_get<TransformLocal>(entity)) {
        xform->flags.set(TransformFlag::LOCAL_DIRTY);
    }

    if (parent.entity != entt::null && world.registry.valid(parent.entity)) {
        world.add_child(parent, SceneNode(entity));
    }

    for (const auto& child_clip : clip.children) {
        instantiate_subtree(world, child_clip, SceneNode(entity), scene_mgr, scripting, false, truth);
    }

    return entity;
}

static Entity clone_entity_subtree(
    World&             world,
    Entity             src,
    SceneNode          parent,
    SceneManager*      scene_mgr,
    const ScriptLayer* scripting,
    bool               make_unique_name)
{
    String base_name = get_entity_display_name(world, src);
    String name      = make_unique_name
                           ? (scene_mgr ? scene_mgr->resolve_unique_name(parent, base_name) : (base_name + " (Copy)"))
                           : base_name;

    Entity dst = world.create(name);

    bool cloned_transform = false;
    if (scripting) {
        for (const auto& desc : scripting->get_components()) {
            if (!desc.clone_component) {
                continue;
            }
            if (desc.clone_component(world, SceneNode(src), SceneNode(dst))) {
                if (desc.name && StringView(desc.name) == "TransformLocal") {
                    cloned_transform = true;
                }
            }
        }
    }

    if (!cloned_transform) {
        if (auto t = world.registry.try_get<TransformLocal>(src)) {
            world.registry.emplace_or_replace<TransformLocal>(dst, *t);
        }
    }

    if (auto xform = world.registry.try_get<TransformLocal>(dst)) {
        xform->flags.set(TransformFlag::LOCAL_DIRTY);
    }

    if (parent.entity != entt::null && world.registry.valid(parent.entity)) {
        world.add_child(parent, SceneNode(dst));
    }

    if (auto children = world.registry.try_get<Children>(src)) {
        auto child_nodes = children->nodes;
        for (auto child : child_nodes) {
            if (child.entity != entt::null && world.registry.valid(child.entity)) {
                clone_entity_subtree(world, child.entity, SceneNode(dst), scene_mgr, scripting, false);
            }
        }
    }

    return dst;
}

static void finalize_created_entity(AppContext& context, World& world, Entity entity, String label)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    if (auto truth = context.services.try_get<EditorTruth*>()) {
        truth->record_create_subtree(world, entity, std::move(label));
    } else if (auto scene_mgr = context.services.try_get<SceneManager*>()) {
        scene_mgr->set_dirty(true);
    }

    select_entity(context, entity);
}

static SceneNode resolve_sibling_parent(AppContext& context, const World& world, Entity entity)
{
    if (auto parent = world.registry.try_get<Parent>(entity)) {
        if (parent->node.entity != entt::null && world.registry.valid(parent->node.entity)) {
            return parent->node;
        }
    }
    SceneNode root = resolve_active_root(context);
    if (root.entity != entt::null && root.entity != entity) {
        return root;
    }
    return SceneNode{};
}

static void collect_editable_subtree(const World& world, Entity root, Vector<Entity>& out)
{
    if (auto children = world.registry.try_get<Children>(root)) {
        for (auto child : children->nodes) {
            if (child.entity != entt::null && world.registry.valid(child.entity)) {
                out.push_back(child.entity);
                collect_editable_subtree(world, child.entity, out);
            }
        }
    }
}

static Vector<Entity> resolve_action_targets(AppContext& context, Entity explicit_entity)
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return {};
    }

    if (explicit_entity != entt::null) {
        if (is_editable_entity(context, explicit_entity)) {
            return {explicit_entity};
        }
        return {};
    }

    Vector<Entity> selected = get_selected_entities(context);
    return filter_top_level_entities(*world, selected);
}

static usize find_child_index(const World& world, Entity parent, Entity child)
{
    auto children = world.registry.try_get<Children>(parent);
    if (!children) {
        return 0;
    }
    for (usize i = 0; i < children->nodes.size(); ++i) {
        if (children->nodes[i].entity == child) {
            return i;
        }
    }
    return children->nodes.size();
}

static void accumulate_entity_world_bounds(
    const World& world,
    AssetServer* ams,
    Entity       entity,
    Vector3&     out_min,
    Vector3&     out_max,
    bool&        has_any)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    if (auto tw = world.registry.try_get<TransformWorld>(entity)) {
        Bounds3D local_box(Vector3(-0.5f), Vector3(0.5f));
        if (auto mesh_comp = world.registry.try_get<Mesh>(entity)) {
            const MeshAsset*     asset = nullptr;
            Ref<const MeshAsset> asset_pin;
            if (const auto proc = find_procedural_mesh(mesh_comp->mesh.guid)) {
                asset = proc;
            } else if (ams && mesh_comp->mesh.valid()) {
                asset_pin = ams->get_asset(mesh_comp->mesh);
                if (!asset_pin) {
                    (void)ams->load_asset<MeshAsset>(mesh_comp->mesh.guid);
                    asset_pin = ams->get_asset(mesh_comp->mesh);
                }
                asset = asset_pin.get();
            }
            if (asset) {
                Vector3 ext = asset->max_bounds - asset->min_bounds;
                if (ext.x > 1e-4f || ext.y > 1e-4f || ext.z > 1e-4f) {
                    local_box = Bounds3D(asset->min_bounds, asset->max_bounds);
                }
            }
        }

        const Vector3 corners[8] = {
            {local_box.min.x, local_box.min.y, local_box.min.z},
            {local_box.max.x, local_box.min.y, local_box.min.z},
            {local_box.min.x, local_box.max.y, local_box.min.z},
            {local_box.max.x, local_box.max.y, local_box.min.z},
            {local_box.min.x, local_box.min.y, local_box.max.z},
            {local_box.max.x, local_box.min.y, local_box.max.z},
            {local_box.min.x, local_box.max.y, local_box.max.z},
            {local_box.max.x, local_box.max.y, local_box.max.z},
        };
        for (const auto& c : corners) {
            Vector3 wp = Vector3(tw->xform * Vector4(c, 1.0f));
            if (!has_any) {
                out_min = wp;
                out_max = wp;
                has_any = true;
            } else {
                out_min = glm::min(out_min, wp);
                out_max = glm::max(out_max, wp);
            }
        }
    }

    if (auto children = world.registry.try_get<Children>(entity)) {
        for (auto child : children->nodes) {
            accumulate_entity_world_bounds(world, ams, child.entity, out_min, out_max, has_any);
        }
    }
}

static bool frame_world_bounds(AppContext& context, const Vector3& bounds_min, const Vector3& bounds_max, Entity exclude_camera = entt::null)
{
    Vector3 center = (bounds_min + bounds_max) * 0.5f;
    float   radius = glm::length(bounds_max - bounds_min) * 0.5f;

    auto scene_view = context.services.try_get<SceneView*>();
    if (scene_view && scene_view->is_using_editor_camera(context)) {
        auto&   ed_cam   = scene_view->get_editor_camera();
        float   half_fov = glm::radians(std::clamp(ed_cam.camera.fov, 10.0f, 150.0f) * 0.5f);
        float   dist     = std::max((radius / std::max(std::sin(half_fov), 0.1f)) * 1.25f, 2.5f);
        Vector3 forward  = ed_cam.forward();
        if (glm::length(forward) < 1e-4f) {
            forward = Vector3(0.0f, 0.0f, -1.0f);
        }
        ed_cam.look_at(center - forward * dist, center);
        return true;
    }

    auto world = context.services.try_get<World*>();
    if (!world) {
        return false;
    }

    Entity cam_entity = entt::null;
    if (scene_view) {
        Entity preview = scene_view->get_preview_camera();
        if (preview != entt::null && world->registry.valid(preview) &&
            world->registry.any_of<Camera>(preview) &&
            world->registry.any_of<TransformWorld>(preview) &&
            world->registry.any_of<TransformLocal>(preview)) {
            cam_entity = preview;
        }
    }
    if (cam_entity == entt::null) {
        auto cam_view = world->registry.view<Camera, TransformWorld, TransformLocal>();
        if (cam_view.begin() != cam_view.end()) {
            cam_entity = *cam_view.begin();
        }
    }
    if (cam_entity == entt::null || cam_entity == exclude_camera) {
        return false;
    }

    float dist      = std::max(radius * 2.5f, 2.5f);
    auto& cam_world = world->registry.get<TransformWorld>(cam_entity);
    auto& cam_local = world->registry.get<TransformLocal>(cam_entity);

    Vector3 forward = -Vector3(cam_world.xform[2]);
    if (glm::length(forward) < 1e-4f) {
        forward = Vector3(0.0f, 0.0f, -1.0f);
    } else {
        forward = glm::normalize(forward);
    }

    Vector3   new_cam_pos = center - forward * dist;
    Matrix4x4 new_world   = cam_world.xform;
    new_world[3]          = Vector4(new_cam_pos, 1.0f);

    if (auto parent = world->registry.try_get<Parent>(cam_entity); parent && parent->node.entity != entt::null && world->registry.valid(parent->node.entity)) {
        auto&     parent_world = world->registry.get<TransformWorld>(parent->node.entity);
        Matrix4x4 local_mat    = glm::inverse(parent_world.xform) * new_world;
        decompose_transform(local_mat, cam_local.position, cam_local.rotation, cam_local.scale);
    } else {
        decompose_transform(new_world, cam_local.position, cam_local.rotation, cam_local.scale);
    }

    cam_world.xform = new_world;
    cam_local.flags.set(TransformFlag::LOCAL_DIRTY);
    return true;
}

// -----------------------------------------------------------------------------
// EditorRecentScenes
// -----------------------------------------------------------------------------

EditorRecentScenes::EditorRecentScenes(const Path& storage_path)
    : storage_path(storage_path)
{
    load_from_disk();
}

EditorRecentScenes::~EditorRecentScenes()
{
    if (alive_token) {
        *alive_token = false;
    }
}

void EditorRecentScenes::bind(AppContext& context)
{
    bound_scene_mgr = context.services.try_get<SceneManager*>();
    if (!bound_scene_mgr) {
        return;
    }

    auto alive = alive_token;
    bound_scene_mgr->on_loaded([this, alive](SceneInstanceID id) {
        if (!alive || !*alive || !bound_scene_mgr) {
            return;
        }
        if (auto inst = bound_scene_mgr->get_instance(id); inst && !inst->path.empty()) {
            add(inst->path);
        }
    });
}

void EditorRecentScenes::add(const Path& scene_path)
{
    String normalized = scene_path.generic_string();
    if (normalized.empty()) {
        return;
    }

    recent.erase(std::remove(recent.begin(), recent.end(), normalized), recent.end());
    recent.insert(recent.begin(), std::move(normalized));
    if (recent.size() > MAX_RECENT) {
        recent.resize(MAX_RECENT);
    }
    save_to_disk();
}

void EditorRecentScenes::remove(const Path& scene_path)
{
    String normalized = scene_path.generic_string();
    auto   before     = recent.size();
    recent.erase(std::remove(recent.begin(), recent.end(), normalized), recent.end());
    if (recent.size() != before) {
        save_to_disk();
    }
}

void EditorRecentScenes::clear()
{
    if (recent.empty()) {
        return;
    }
    recent.clear();
    save_to_disk();
}

void EditorRecentScenes::load_from_disk()
{
    recent.clear();
    if (storage_path.empty() || !fs::exists(storage_path)) {
        return;
    }

    try {
        std::ifstream f(storage_path);
        if (!f.is_open()) {
            return;
        }
        JSON j = JSON::parse(f);
        if (!j.is_array()) {
            return;
        }
        for (const auto& entry : j) {
            if (!entry.is_string()) {
                continue;
            }
            String s = entry.get<String>();
            if (s.empty()) {
                continue;
            }
            if (std::find(recent.begin(), recent.end(), s) == recent.end()) {
                recent.push_back(std::move(s));
                if (recent.size() >= MAX_RECENT) {
                    break;
                }
            }
        }
    } catch (...) {
        recent.clear();
    }
}

void EditorRecentScenes::save_to_disk() const
{
    if (storage_path.empty()) {
        return;
    }

    try {
        std::error_code ec;
        if (storage_path.has_parent_path()) {
            fs::create_directories(storage_path.parent_path(), ec);
        }
        JSON j = JSON::array();
        for (const auto& s : recent) {
            j.push_back(s);
        }
        std::ofstream f(storage_path);
        if (f.is_open()) {
            f << j.dump(2);
        }
    } catch (...) {
    }
}

// -----------------------------------------------------------------------------
// Selection & Parent Resolution Helpers
// -----------------------------------------------------------------------------

SceneNode lyra::resolve_active_root(AppContext& context)
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto world     = context.services.try_get<World*>();
    if (!scene_mgr || !world) {
        return SceneNode{};
    }
    if (const auto active = scene_mgr->get_active()) {
        if (active->root.entity != entt::null && world->registry.valid(active->root.entity)) {
            return active->root;
        }
    }
    return SceneNode{};
}

SceneNode lyra::resolve_target_parent(AppContext& context, SceneNode explicit_parent)
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return SceneNode{};
    }

    if (explicit_parent.entity != entt::null && world->registry.valid(explicit_parent.entity)) {
        return explicit_parent;
    }

    Entity primary = get_selected_entity(context);
    if (primary != entt::null) {
        return SceneNode(primary);
    }

    return resolve_active_root(context);
}

Entity lyra::get_selected_entity(AppContext& context)
{
    auto world = context.services.try_get<World*>();
    auto sel   = context.services.try_get<HierarchyView::Selection*>();
    if (!world || !sel) {
        return entt::null;
    }
    sel->sync_with_world(*world);
    return sel->node.entity;
}

Vector<Entity> lyra::get_selected_entities(AppContext& context)
{
    Vector<Entity> out;
    auto           world = context.services.try_get<World*>();
    auto           sel   = context.services.try_get<HierarchyView::Selection*>();
    if (!world || !sel) {
        return out;
    }

    sel->sync_with_world(*world);
    out.reserve(sel->entities.size());
    for (Entity e : sel->entities) {
        if (is_editable_entity(context, e)) {
            out.push_back(e);
        }
    }
    return out;
}

Vector<Entity> lyra::filter_top_level_entities(const World& world, View<Entity> entities)
{
    Vector<Entity> out;
    out.reserve(entities.size());

    auto in_set = [&](Entity candidate) -> bool {
        return std::find(entities.begin(), entities.end(), candidate) != entities.end();
    };

    for (Entity e : entities) {
        if (e == entt::null || !world.registry.valid(e)) {
            continue;
        }
        bool   has_selected_ancestor = false;
        Entity cursor                = e;
        while (auto parent = world.registry.try_get<Parent>(cursor)) {
            Entity p = parent->node.entity;
            if (p == entt::null || !world.registry.valid(p) || p == cursor) {
                break;
            }
            if (in_set(p)) {
                has_selected_ancestor = true;
                break;
            }
            cursor = p;
        }
        if (!has_selected_ancestor && std::find(out.begin(), out.end(), e) == out.end()) {
            out.push_back(e);
        }
    }
    return out;
}

bool lyra::is_editable_entity(AppContext& context, Entity entity)
{
    auto world = context.services.try_get<World*>();
    if (!world || entity == entt::null || !world->registry.valid(entity)) {
        return false;
    }
    SceneNode root = resolve_active_root(context);
    if (root.entity != entt::null && root.entity == entity) {
        return false;
    }
    return true;
}

void lyra::select_entity(AppContext& context, Entity entity)
{
    if (auto sel = context.services.try_get<HierarchyView::Selection*>()) {
        if (entity != entt::null) {
            sel->select_only(entity);
        } else {
            sel->clear();
        }
    }
}

void lyra::select_entities(AppContext& context, View<Entity> entities)
{
    if (auto sel = context.services.try_get<HierarchyView::Selection*>()) {
        sel->select_many(entities);
    }
}

void lyra::select_all_entities(AppContext& context)
{
    auto world = context.services.try_get<World*>();
    auto sel   = context.services.try_get<HierarchyView::Selection*>();
    if (!world || !sel) {
        return;
    }

    Vector<Entity> all;
    SceneNode      root = resolve_active_root(context);
    if (root.entity != entt::null) {
        collect_editable_subtree(*world, root.entity, all);
    } else if (auto tree = context.services.try_get<SceneTree*>()) {
        for (auto root_idx : *tree) {
            Entity e = tree->at(root_idx).entity;
            if (is_editable_entity(context, e)) {
                all.push_back(e);
                collect_editable_subtree(*world, e, all);
            }
        }
    }

    sel->select_many(all);
}

void lyra::clear_selection(AppContext& context)
{
    select_entity(context, entt::null);
}

// -----------------------------------------------------------------------------
// Entity Creation & Model Spawning Helpers
// -----------------------------------------------------------------------------

Entity lyra::create_empty_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "ChildNode") : "ChildNode";
    Entity    entity        = world->create(name);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_camera_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "Camera") : "Camera";
    Entity    entity        = world->create(name);
    world->add_component<Camera>(entity);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_directional_light_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "DirectionalLight") : "DirectionalLight";
    Entity    entity        = world->create(name);
    world->add_component<DirectionalLight>(entity);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_sun_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "Sun") : "Sun";
    Entity    entity        = world->create(name);
    world->add_component<DirectionalLight>(entity);
    world->add_component<Sun>(entity);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_point_light_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "PointLight") : "PointLight";
    Entity    entity        = world->create(name);
    world->add_component<PointLight>(entity);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_spot_light_entity(AppContext& context, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world) {
        return entt::null;
    }

    SceneNode target_parent = resolve_target_parent(context, parent);
    String    name          = scene_mgr ? scene_mgr->resolve_unique_name(target_parent, "SpotLight") : "SpotLight";
    Entity    entity        = world->create(name);
    world->add_component<SpotLight>(entity);
    if (target_parent.entity != entt::null) {
        world->add_child(target_parent, SceneNode(entity));
    }
    finalize_created_entity(context, *world, entity, "Create " + name);
    return entity;
}

Entity lyra::create_primitive_entity(AppContext& context, PrimitiveMeshKind kind, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!world || !scene_mgr) {
        return entt::null;
    }

    SpawnParams params;
    params.parent = resolve_target_parent(context, parent);

    SceneNode node{};
    String    label;
    switch (kind) {
        case PrimitiveMeshKind::CUBE:
            params.position = Vector3(0.0f, 0.5f, 0.0f);
            node            = scene_mgr->spawn_cube(params);
            label           = "Create Cube";
            break;
        case PrimitiveMeshKind::SPHERE:
            params.position = Vector3(0.0f, 0.5f, 0.0f);
            node            = scene_mgr->spawn_sphere(params);
            label           = "Create Sphere";
            break;
        case PrimitiveMeshKind::PLANE:
            params.position = Vector3(0.0f, 0.0f, 0.0f);
            node            = scene_mgr->spawn_plane(params);
            label           = "Create Plane";
            break;
        case PrimitiveMeshKind::CYLINDER:
            params.position = Vector3(0.0f, 0.5f, 0.0f);
            node            = scene_mgr->spawn_cylinder(params);
            label           = "Create Cylinder";
            break;
        case PrimitiveMeshKind::ICOSPHERE:
            params.position = Vector3(0.0f, 0.5f, 0.0f);
            node            = scene_mgr->spawn_icosphere(params);
            label           = "Create Icosphere";
            break;
    }

    finalize_created_entity(context, *world, node.entity, std::move(label));
    return node.entity;
}

Entity lyra::spawn_model_asset(AppContext& context, StringView asset_path, SceneNode parent)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto ams       = context.services.try_get<AssetServer*>();
    if (!world || !scene_mgr || !ams) {
        return entt::null;
    }

    String path_str(asset_path);
    Path   model_path(path_str);

    auto model_handle = ams->load_asset<ModelAsset>(path_str.c_str());
    if (!model_handle) {
        model_handle = ams->load_asset<ModelAsset>(model_path.filename().generic_string().c_str());
    }
    if (!model_handle && ams->has_cooker_for(model_path)) {
        auto [full_path, rel_path] = ams->resolve_asset_path(model_path);
        auto fut                   = ams->import_asset(rel_path, false);
        auto cooked_guid           = fut.get();
        if (cooked_guid && *cooked_guid != 0) {
            model_handle = ams->load_asset<ModelAsset>(*cooked_guid);
        }
    }

    if (model_handle && model_handle->valid()) {
        SpawnParams params;
        params.parent = (parent.entity != entt::null && world->registry.valid(parent.entity)) ? parent : resolve_active_root(context);
        params.name   = model_path.stem().string();
        auto node     = scene_mgr->spawn(*model_handle, params);
        if (node.entity != entt::null) {
            finalize_created_entity(context, *world, node.entity, "Spawn " + params.name);
            return node.entity;
        }
    }

    ui::dialog::alert(
        "Spawn Failed",
        "Failed to load or spawn model asset:\n" + model_path.filename().string() + "\n\nSee console log for error details.",
        ui::StatusRole::Error);
    return entt::null;
}

// -----------------------------------------------------------------------------
// Shared Entity Edit Actions (Multi-Selection Aware)
// -----------------------------------------------------------------------------

Entity lyra::duplicate_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return entt::null;
    }

    Vector<Entity> targets = resolve_action_targets(context, entity);
    if (targets.empty()) {
        return entt::null;
    }

    String tx_label = (targets.size() == 1)
                          ? ("Duplicate " + get_entity_display_name(*world, targets[0]))
                          : ("Duplicate " + std::to_string(targets.size()) + " Entities");

    Vector<Entity> clones;
    clones.reserve(targets.size());
    {
        ScopedTransaction scope(truth, tx_label);
        for (Entity target : targets) {
            SceneNode parent = resolve_sibling_parent(context, *world, target);
            Entity    clone  = clone_entity_subtree(*world, target, parent, scene_mgr, scripting, true);
            String    name   = get_entity_display_name(*world, clone);
            if (truth) {
                truth->record_create_subtree(*world, clone, "Duplicate " + name);
            } else if (scene_mgr) {
                scene_mgr->set_dirty(true);
            }
            clones.push_back(clone);
        }
    }

    select_entities(context, clones);
    return clones.empty() ? entt::null : clones.back();
}

bool lyra::delete_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return false;
    }

    Vector<Entity> targets = resolve_action_targets(context, entity);
    if (targets.empty()) {
        return false;
    }

    String tx_label = (targets.size() == 1)
                          ? ("Delete " + get_entity_display_name(*world, targets[0]))
                          : ("Delete " + std::to_string(targets.size()) + " Entities");

    {
        ScopedTransaction scope(truth, tx_label);
        for (Entity target : targets) {
            String name = get_entity_display_name(*world, target);
            if (truth) {
                truth->destroy_subtree_recorded(*world, target, "Delete " + name);
            } else {
                world->destroy_tree(SceneNode(target));
                if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        }
    }

    if (auto sel = context.services.try_get<HierarchyView::Selection*>()) {
        sel->sync_with_world(*world);
    }
    return true;
}

bool lyra::copy_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto clipboard = context.services.try_get<EditorClipboard*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!world || !clipboard) {
        return false;
    }

    Vector<Entity> targets = resolve_action_targets(context, entity);
    if (targets.empty()) {
        return false;
    }

    Vector<EntityClipboardNode> nodes;
    nodes.reserve(targets.size());
    for (Entity target : targets) {
        nodes.push_back(capture_subtree(*world, target, scripting));
    }
    clipboard->set(std::move(nodes), std::move(targets));
    return true;
}

bool lyra::cut_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto clipboard = context.services.try_get<EditorClipboard*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!world || !clipboard) {
        return false;
    }

    Vector<Entity> targets = resolve_action_targets(context, entity);
    if (targets.empty()) {
        return false;
    }

    Vector<EntityClipboardNode> nodes;
    nodes.reserve(targets.size());
    for (Entity target : targets) {
        nodes.push_back(capture_subtree(*world, target, scripting));
    }
    clipboard->set(std::move(nodes));

    String tx_label = (targets.size() == 1)
                          ? ("Cut " + get_entity_display_name(*world, targets[0]))
                          : ("Cut " + std::to_string(targets.size()) + " Entities");

    {
        ScopedTransaction scope(truth, tx_label);
        for (Entity target : targets) {
            String name = get_entity_display_name(*world, target);
            if (truth) {
                truth->destroy_subtree_recorded(*world, target, "Cut " + name);
            } else {
                world->destroy_tree(SceneNode(target));
                if (scene_mgr) {
                    scene_mgr->set_dirty(true);
                }
            }
        }
    }

    clear_selection(context);
    return true;
}

Entity lyra::paste_entity_action(AppContext& context)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto clipboard = context.services.try_get<EditorClipboard*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || !clipboard || !clipboard->has_data()) {
        return entt::null;
    }

    const auto& roots   = clipboard->get_roots();
    const auto& sources = clipboard->get_source_entities();

    Entity    selected      = get_selected_entity(context);
    bool      same_as_src   = (selected != entt::null) && (std::find(sources.begin(), sources.end(), selected) != sources.end());
    SceneNode target_parent = same_as_src ? resolve_sibling_parent(context, *world, selected) : resolve_target_parent(context);

    String tx_label = (roots.size() == 1)
                          ? ("Paste " + roots[0].name)
                          : ("Paste " + std::to_string(roots.size()) + " Entities");

    Vector<Entity> pasted_entities;
    pasted_entities.reserve(roots.size());
    {
        ScopedTransaction scope(truth, tx_label);
        for (const auto& clip : roots) {
            Entity pasted = instantiate_subtree(*world, clip, target_parent, scene_mgr, scripting, true);
            String name   = get_entity_display_name(*world, pasted);
            if (truth) {
                truth->record_create_subtree(*world, pasted, "Paste " + name);
            } else if (scene_mgr) {
                scene_mgr->set_dirty(true);
            }
            pasted_entities.push_back(pasted);
        }
    }

    select_entities(context, pasted_entities);
    return pasted_entities.empty() ? entt::null : pasted_entities.back();
}

// -----------------------------------------------------------------------------
// Hierarchy Reparenting, Reordering & Camera Focus
// -----------------------------------------------------------------------------

bool lyra::is_ancestor_of(const World& world, Entity potential_ancestor, Entity node)
{
    if (potential_ancestor == entt::null || node == entt::null) {
        return false;
    }
    if (potential_ancestor == node) {
        return true;
    }

    Entity cursor = node;
    while (auto parent = world.registry.try_get<Parent>(cursor)) {
        Entity p = parent->node.entity;
        if (p == entt::null || !world.registry.valid(p) || p == cursor) {
            break;
        }
        if (p == potential_ancestor) {
            return true;
        }
        cursor = p;
    }
    return false;
}

bool lyra::can_reparent_entity(AppContext& context, Entity entity, SceneNode new_parent)
{
    auto world = context.services.try_get<World*>();
    if (!world || !is_editable_entity(context, entity)) {
        return false;
    }

    SceneNode resolved_parent = (new_parent.entity != entt::null) ? new_parent : resolve_active_root(context);
    if (resolved_parent.entity == entt::null || !world->registry.valid(resolved_parent.entity)) {
        return false;
    }

    if (is_ancestor_of(*world, entity, resolved_parent.entity)) {
        return false;
    }
    return true;
}

bool lyra::reparent_entities_action(AppContext& context, View<Entity> entities, SceneNode new_parent, Optional<usize> insert_index)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return false;
    }

    SceneNode target_parent = (new_parent.entity != entt::null) ? new_parent : resolve_active_root(context);
    if (target_parent.entity == entt::null || !world->registry.valid(target_parent.entity)) {
        return false;
    }

    Vector<Entity> top_level = filter_top_level_entities(*world, entities);
    Vector<Entity> movable;
    movable.reserve(top_level.size());
    for (Entity e : top_level) {
        if (can_reparent_entity(context, e, target_parent)) {
            movable.push_back(e);
        }
    }
    if (movable.empty()) {
        return false;
    }

    // Capture each entity's before/after snapshot sequentially around its move so every op is strictly invertible (R1).
    TruthTransaction tx;
    bool             changed   = false;
    usize            cur_index = insert_index.value_or(SIZE_MAX);

    for (Entity e : movable) {
        Entity old_parent = entt::null;
        if (auto p = world->registry.try_get<Parent>(e)) {
            old_parent = p->node.entity;
        }
        usize old_index = (old_parent == target_parent.entity) ? find_child_index(*world, target_parent.entity, e) : SIZE_MAX;

        Optional<EntitySnapshot> before_snap;
        if (truth) {
            before_snap = truth->capture_entity(*world, e);
        }

        bool entity_changed = false;
        if (old_parent != target_parent.entity) {
            if (insert_index.has_value()) {
                world->reparent_at(SceneNode(e), target_parent, cur_index);
                usize clamped = find_child_index(*world, target_parent.entity, e);
                cur_index     = clamped + 1;
            } else {
                world->reparent(SceneNode(e), target_parent);
            }
            entity_changed = true;
        } else if (insert_index.has_value()) {
            const Children* children    = world->registry.try_get<Children>(target_parent.entity);
            usize           count       = children ? children->nodes.size() : 0;
            usize           desired     = std::min(cur_index, count);
            usize           target_slot = (old_index < desired) ? (desired - 1) : desired;
            if (world->reorder_child(target_parent, SceneNode(e), target_slot)) {
                entity_changed = true;
            }
            cur_index = target_slot + 1;
        }

        if (entity_changed) {
            changed = true;
            if (auto xform = world->registry.try_get<TransformLocal>(e)) {
                xform->flags.set(TransformFlag::LOCAL_DIRTY);
            }
            if (truth && before_snap.has_value()) {
                tx.ops.push_back(TruthOp{
                    .kind   = TruthOpKind::MODIFY_ENTITY,
                    .before = std::move(*before_snap),
                    .after  = truth->capture_entity(*world, e),
                });
            }
        }
    }

    if (!changed) {
        return false;
    }

    if (truth && !tx.ops.empty()) {
        tx.label = (movable.size() == 1)
                       ? ("Reparent " + get_entity_display_name(*world, movable[0]))
                       : ("Reparent " + std::to_string(movable.size()) + " Entities");
        truth->commit(std::move(tx));
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }

    return true;
}

bool lyra::focus_camera_on_entity(AppContext& context, Entity entity)
{
    auto world = context.services.try_get<World*>();
    auto ams   = context.services.try_get<AssetServer*>();
    if (!world || entity == entt::null || !world->registry.valid(entity)) {
        return false;
    }

    Vector3 bounds_min(0.0f);
    Vector3 bounds_max(0.0f);
    bool    has_bounds = false;
    accumulate_entity_world_bounds(*world, ams, entity, bounds_min, bounds_max, has_bounds);
    if (!has_bounds) {
        return false;
    }

    return frame_world_bounds(context, bounds_min, bounds_max, entity);
}

bool lyra::focus_camera_on_selection(AppContext& context)
{
    auto world = context.services.try_get<World*>();
    auto ams   = context.services.try_get<AssetServer*>();
    if (!world) {
        return false;
    }

    Vector<Entity> targets = get_selected_entities(context);
    if (targets.empty()) {
        return false;
    }

    Vector3 bounds_min(0.0f);
    Vector3 bounds_max(0.0f);
    bool    has_bounds = false;
    for (Entity entity : targets) {
        accumulate_entity_world_bounds(*world, ams, entity, bounds_min, bounds_max, has_bounds);
    }
    if (!has_bounds) {
        return false;
    }

    Entity exclude = (targets.size() == 1) ? targets[0] : entt::null;
    return frame_world_bounds(context, bounds_min, bounds_max, exclude);
}

bool lyra::align_camera_to_view(AppContext& context)
{
    auto world      = context.services.try_get<World*>();
    auto scene_view = context.services.try_get<SceneView*>();
    auto scene_mgr  = context.services.try_get<SceneManager*>();
    auto truth      = context.services.try_get<EditorTruth*>();
    if (!world || !scene_view) {
        return false;
    }

    // prefer selected camera, then previewed camera, then first scene camera
    Entity target_cam = entt::null;
    Entity selected   = get_selected_entity(context);
    if (selected != entt::null && world->registry.valid(selected) &&
        world->registry.any_of<Camera>(selected) &&
        world->registry.any_of<TransformLocal>(selected) &&
        world->registry.any_of<TransformWorld>(selected)) {
        target_cam = selected;
    } else if (Entity preview = scene_view->get_preview_camera();
        preview != entt::null && world->registry.valid(preview) &&
        world->registry.any_of<Camera>(preview) &&
        world->registry.any_of<TransformLocal>(preview) &&
        world->registry.any_of<TransformWorld>(preview)) {
        target_cam = preview;
    } else {
        auto cam_view = world->registry.view<Camera, TransformLocal, TransformWorld>();
        if (cam_view.begin() != cam_view.end()) {
            target_cam = *cam_view.begin();
        }
    }

    if (target_cam == entt::null) {
        return false;
    }

    if (truth) {
        truth->begin_modify(*world, target_cam, "Align Camera to View");
    }

    Matrix4x4 new_world = scene_view->get_editor_camera().world_matrix();
    auto&     cam_local = world->registry.get<TransformLocal>(target_cam);
    auto&     cam_world = world->registry.get<TransformWorld>(target_cam);

    if (auto parent = world->registry.try_get<Parent>(target_cam);
        parent && parent->node.entity != entt::null && world->registry.valid(parent->node.entity)) {
        auto&     parent_world = world->registry.get<TransformWorld>(parent->node.entity);
        Matrix4x4 local_mat    = glm::inverse(parent_world.xform) * new_world;
        decompose_transform(local_mat, cam_local.position, cam_local.rotation, cam_local.scale);
    } else {
        decompose_transform(new_world, cam_local.position, cam_local.rotation, cam_local.scale);
    }

    cam_world.xform = new_world;
    cam_local.flags.set(TransformFlag::LOCAL_DIRTY);

    if (truth) {
        truth->end_modify(*world, target_cam);
    } else if (scene_mgr) {
        scene_mgr->set_dirty(true);
    }
    return true;
}

bool lyra::align_view_to_selected(AppContext& context)
{
    auto world      = context.services.try_get<World*>();
    auto scene_view = context.services.try_get<SceneView*>();
    if (!world || !scene_view) {
        return false;
    }

    Entity selected = get_selected_entity(context);
    if (selected == entt::null || !world->registry.valid(selected) || !world->registry.any_of<TransformWorld>(selected)) {
        return false;
    }

    const auto& tw = world->registry.get<TransformWorld>(selected);
    scene_view->get_editor_camera().set_from_world_matrix(tw.xform);
    scene_view->set_preview_camera(entt::null);
    return true;
}

// -----------------------------------------------------------------------------
// Play-Mode Scene Snapshot Helpers
// -----------------------------------------------------------------------------

ScenePlaySnapshot lyra::capture_play_snapshot(AppContext& context, Entity preview_camera)
{
    ScenePlaySnapshot snapshot{};
    auto              world     = context.services.try_get<World*>();
    auto              scene_mgr = context.services.try_get<SceneManager*>();
    auto              scripting = context.services.try_get<ScriptLayer*>();
    auto              truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return snapshot;
    }

    snapshot.active    = true;
    snapshot.was_dirty = scene_mgr ? scene_mgr->is_dirty() : false;

    SceneNode       active_root = resolve_active_root(context);
    HashSet<Entity> owned_roots;
    HashSet<Entity> additive_roots;
    if (active_root.entity != entt::null) {
        owned_roots.insert(active_root.entity);
    }

    // capture additive scene instances FIRST (they may be parented under active_root or rootless)
    if (scene_mgr) {
        for (const auto& inst : scene_mgr->get_instances()) {
            if (inst.is_active || inst.root.entity == entt::null || !world->registry.valid(inst.root.entity)) {
                continue;
            }
            owned_roots.insert(inst.root.entity);
            additive_roots.insert(inst.root.entity);
            bool parented_to_active = false;
            if (auto p = world->registry.try_get<Parent>(inst.root.entity)) {
                parented_to_active = (active_root.entity != entt::null && p->node.entity == active_root.entity);
            }
            snapshot.additive_scenes.push_back(AdditiveSceneSnapshot{
                .instance_id        = inst.id,
                .parented_to_active = parented_to_active,
                .root_subtree       = capture_subtree(*world, inst.root.entity, scripting, truth),
            });
        }
    }

    if (active_root.entity != entt::null) {
        if (auto children = world->registry.try_get<Children>(active_root.entity)) {
            snapshot.root_children.reserve(children->nodes.size());
            for (auto child : children->nodes) {
                if (child.entity != entt::null && world->registry.valid(child.entity) && !additive_roots.contains(child.entity)) {
                    snapshot.root_children.push_back(capture_subtree(*world, child.entity, scripting, truth));
                }
            }
        }
    }

    // capture any remaining top-level non-persistent entities outside managed scene roots
    for (auto entity : world->registry.view<entt::entity>()) {
        if (owned_roots.contains(entity) || world->registry.any_of<DontDestroyOnLoad>(entity)) {
            continue;
        }
        if (!world->registry.any_of<Parent>(entity)) {
            snapshot.orphan_roots.push_back(capture_subtree(*world, entity, scripting, truth));
        }
    }

    if (truth) {
        for (Entity sel_ent : get_selected_entities(context)) {
            TruthID id = truth->find_id(sel_ent);
            if (id != INVALID_TRUTH_ID) {
                snapshot.selected_truth_ids.push_back(id);
            }
        }
        if (preview_camera != entt::null && world->registry.valid(preview_camera)) {
            snapshot.preview_camera_truth_id = truth->find_id(preview_camera);
        }
    }

    return snapshot;
}

bool lyra::restore_play_snapshot(AppContext& context, const ScenePlaySnapshot& snapshot, Entity* out_preview_camera)
{
    if (!snapshot.active) {
        return false;
    }

    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return false;
    }

    SceneNode active_root = resolve_active_root(context);

    // Unload any additive scenes that were spawned during Play so SceneManager retains no dangling instances (R2).
    if (scene_mgr) {
        HashSet<SceneInstanceID> pre_play_additive_ids;
        for (const auto& add : snapshot.additive_scenes) {
            pre_play_additive_ids.insert(add.instance_id);
        }
        for (const auto& inst : scene_mgr->get_instances()) {
            if (!inst.is_active && !pre_play_additive_ids.contains(inst.id)) {
                (void)scene_mgr->unload(inst.id);
            }
        }
    }

    // destroy all current children of active_root (World::destroy_tree cleans active_root's Children::nodes, R3)
    if (active_root.entity != entt::null) {
        if (auto children = world->registry.try_get<Children>(active_root.entity)) {
            auto nodes_copy = children->nodes;
            for (auto child : nodes_copy) {
                if (child.entity != entt::null && world->registry.valid(child.entity)) {
                    world->destroy_tree(child);
                }
            }
        }
    }

    // destroy any remaining non-persistent rootless entities (including additive roots & runtime-spawned entities)
    Vector<Entity> orphans_to_destroy;
    for (auto entity : world->registry.view<entt::entity>()) {
        if (entity == active_root.entity || world->registry.any_of<DontDestroyOnLoad>(entity)) {
            continue;
        }
        if (!world->registry.any_of<Parent>(entity)) {
            orphans_to_destroy.push_back(entity);
        }
    }
    for (Entity entity : orphans_to_destroy) {
        if (world->registry.valid(entity)) {
            world->destroy_tree(SceneNode(entity));
        }
    }

    // re-instantiate captured subtrees in original sibling order and rebind TruthIDs + additive SceneInstances
    for (const auto& node : snapshot.root_children) {
        (void)instantiate_subtree(*world, node, active_root, scene_mgr, scripting, false, truth);
    }
    for (const auto& add : snapshot.additive_scenes) {
        SceneNode add_parent    = add.parented_to_active ? active_root : SceneNode{};
        Entity    restored_root = instantiate_subtree(*world, add.root_subtree, add_parent, scene_mgr, scripting, false, truth);
        if (scene_mgr && restored_root != entt::null) {
            (void)scene_mgr->rebind_instance_root(add.instance_id, SceneNode(restored_root));
        }
    }
    for (const auto& node : snapshot.orphan_roots) {
        (void)instantiate_subtree(*world, node, SceneNode{}, scene_mgr, scripting, false, truth);
    }

    if (auto tree = context.services.try_get<SceneTree*>()) {
        tree->update();
    }

    // restore pre-Play selection and preview camera using rebound TruthIDs
    Vector<Entity> restored_selection;
    if (truth) {
        for (TruthID id : snapshot.selected_truth_ids) {
            Entity e = truth->entity_of(id);
            if (e != entt::null && world->registry.valid(e)) {
                restored_selection.push_back(e);
            }
        }
    }
    select_entities(context, restored_selection);

    if (out_preview_camera) {
        Entity restored_cam = entt::null;
        if (truth && snapshot.preview_camera_truth_id != INVALID_TRUTH_ID) {
            Entity candidate = truth->entity_of(snapshot.preview_camera_truth_id);
            if (candidate != entt::null && world->registry.valid(candidate) && world->registry.any_of<Camera>(candidate)) {
                restored_cam = candidate;
            }
        }
        *out_preview_camera = restored_cam;
    }

    if (scene_mgr) {
        scene_mgr->set_dirty(snapshot.was_dirty);
    }

    return true;
}

// -----------------------------------------------------------------------------
// Scene Open / Reload Helpers
// -----------------------------------------------------------------------------

void lyra::ensure_simulation_stopped(AppContext& context)
{
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!scripting || scripting->get_simulation_state() == SimulationState::EDIT) {
        return;
    }

    if (auto session = context.services.try_get<PlaySession*>()) {
        Entity restored_preview = entt::null;
        (void)session->stop(context, &restored_preview);
        if (auto scene_view = context.services.try_get<SceneView*>()) {
            scene_view->set_preview_camera(restored_preview);
        }
        return;
    }

    if (auto scene_view = context.services.try_get<SceneView*>()) {
        (void)scene_view->stop_play_mode(context);
        return;
    }

    if (auto clock = context.services.try_get<FrameTimeContext*>()) {
        clock->total_time = 0.0f;
        clock->paused     = false;
    }
    scripting->reset();
    scripting->set_simulation_state(SimulationState::EDIT);
}

bool lyra::open_scene_with_confirm(AppContext& context, const Path& vpath)
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!scene_mgr || vpath.empty()) {
        return false;
    }

    ensure_simulation_stopped(context);

    if (scene_mgr->is_dirty()) {
        if (!ui::dialog::confirm("Unsaved Changes", "The active scene has unsaved changes. Discard and open this scene?")) {
            return false;
        }
    }

    auto res = scene_mgr->load(vpath, LoadMode::SINGLE);
    if (!res) {
        ui::dialog::alert("Load Failed", "Failed to load scene:\n" + vpath.generic_string() + "\n\n" + res.error(), ui::StatusRole::Error);
        return false;
    }

    if (auto recent = context.services.try_get<EditorRecentScenes*>()) {
        recent->add(vpath);
    }
    return true;
}

bool lyra::reload_active_scene(AppContext& context)
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!scene_mgr) {
        return false;
    }

    ensure_simulation_stopped(context);

    Path active_path = scene_mgr->get_active_path();
    if (active_path.empty()) {
        return false;
    }

    if (scene_mgr->is_dirty()) {
        if (!ui::dialog::confirm("Reload Scene", "The active scene has unsaved changes. Discard changes and reload from disk?")) {
            return false;
        }
    }

    auto res = scene_mgr->load(active_path, LoadMode::SINGLE);
    if (!res) {
        ui::dialog::alert("Reload Failed", "Failed to reload scene:\n" + active_path.generic_string() + "\n\n" + res.error(), ui::StatusRole::Error);
        return false;
    }
    return true;
}
