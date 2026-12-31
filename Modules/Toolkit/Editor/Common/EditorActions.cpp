#include <fstream>

#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "EditorActions.h"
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

static EntityClipboardNode capture_subtree(const World& world, Entity entity, const ScriptLayer* scripting)
{
    EntityClipboardNode node;
    node.name = get_entity_display_name(world, entity);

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

    // fallback snapshots for built-in components if ScriptLayer is absent or omits any
    capture_fallback_component<TransformLocal>(world, entity, "TransformLocal", node.components);
    capture_fallback_component<Camera>(world, entity, "Camera", node.components);
    capture_fallback_component<PointLight>(world, entity, "PointLight", node.components);
    capture_fallback_component<SpotLight>(world, entity, "SpotLight", node.components);
    capture_fallback_component<DirectionalLight>(world, entity, "DirectionalLight", node.components);
    capture_fallback_component<Sun>(world, entity, "Sun", node.components);
    capture_fallback_component<Mesh>(world, entity, "Mesh", node.components);

    if (auto children = world.registry.try_get<Children>(entity)) {
        for (auto child : children->nodes) {
            if (child.entity != entt::null && world.registry.valid(child.entity)) {
                node.children.push_back(capture_subtree(world, child.entity, scripting));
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
    bool                       make_unique_name)
{
    String name = clip.name.empty() ? String("Node") : clip.name;
    if (make_unique_name) {
        name = scene_mgr ? scene_mgr->resolve_unique_name(parent, name) : (name + " (Copy)");
    }

    Entity entity = world.create(name);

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
        instantiate_subtree(world, child_clip, SceneNode(entity), scene_mgr, scripting, false);
    }

    return entity;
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

    if (auto sel = context.services.try_get<HierarchyView::Selection*>()) {
        if (sel->node.entity != entt::null && world->registry.valid(sel->node.entity)) {
            return sel->node;
        }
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
    if (sel->node.entity != entt::null && world->registry.valid(sel->node.entity)) {
        return sel->node.entity;
    }
    return entt::null;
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
        sel->node = (entity != entt::null) ? SceneNode(entity) : SceneNode{};
    }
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
// Shared Entity Edit Actions
// -----------------------------------------------------------------------------

Entity lyra::duplicate_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!world) {
        return entt::null;
    }

    Entity target = (entity != entt::null) ? entity : get_selected_entity(context);
    if (!is_editable_entity(context, target)) {
        return entt::null;
    }

    SceneNode           parent = resolve_sibling_parent(context, *world, target);
    EntityClipboardNode clip   = capture_subtree(*world, target, scripting);
    Entity              clone  = instantiate_subtree(*world, clip, parent, scene_mgr, scripting, true);
    String              name   = get_entity_display_name(*world, clone);
    finalize_created_entity(context, *world, clone, "Duplicate " + name);
    return clone;
}

bool lyra::delete_entity_action(AppContext& context, Entity entity)
{
    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return false;
    }

    Entity target = (entity != entt::null) ? entity : get_selected_entity(context);
    if (!is_editable_entity(context, target)) {
        return false;
    }

    String name = get_entity_display_name(*world, target);
    if (truth) {
        truth->destroy_subtree_recorded(*world, target, "Delete " + name);
    } else {
        world->destroy_tree(SceneNode(target));
        if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
    }

    if (get_selected_entity(context) == target || !world->registry.valid(get_selected_entity(context))) {
        clear_selection(context);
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

    Entity target = (entity != entt::null) ? entity : get_selected_entity(context);
    if (!is_editable_entity(context, target)) {
        return false;
    }

    clipboard->set(capture_subtree(*world, target, scripting), target);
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

    Entity target = (entity != entt::null) ? entity : get_selected_entity(context);
    if (!is_editable_entity(context, target)) {
        return false;
    }

    String name = get_entity_display_name(*world, target);
    clipboard->set(capture_subtree(*world, target, scripting), entt::null);

    if (truth) {
        truth->destroy_subtree_recorded(*world, target, "Cut " + name);
    } else {
        world->destroy_tree(SceneNode(target));
        if (scene_mgr) {
            scene_mgr->set_dirty(true);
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
    if (!world || !clipboard || !clipboard->has_data()) {
        return entt::null;
    }

    Entity    selected      = get_selected_entity(context);
    SceneNode target_parent = {};
    if (selected != entt::null && selected == clipboard->get_source_entity()) {
        // pasting immediately after copying the still-selected entity inserts as a sibling
        target_parent = resolve_sibling_parent(context, *world, selected);
    } else {
        target_parent = resolve_target_parent(context);
    }

    Entity pasted = instantiate_subtree(*world, *clipboard->get_root(), target_parent, scene_mgr, scripting, true);
    String name   = get_entity_display_name(*world, pasted);
    finalize_created_entity(context, *world, pasted, "Paste " + name);
    return pasted;
}

// -----------------------------------------------------------------------------
// Scene Open / Reload Helpers
// -----------------------------------------------------------------------------

bool lyra::open_scene_with_confirm(AppContext& context, const Path& vpath)
{
    auto scene_mgr = context.services.try_get<SceneManager*>();
    if (!scene_mgr || vpath.empty()) {
        return false;
    }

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
