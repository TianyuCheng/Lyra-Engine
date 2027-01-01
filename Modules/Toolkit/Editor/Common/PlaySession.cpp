#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "Common/PlaySession.h"
#include "Common/EditorActions.h"

using namespace lyra;

static const ComponentDescriptor* find_comp_desc(const ScriptLayer* scripting, StringView type_name)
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

static bool has_comp_snap(const Vector<ComponentSnapshot>& comps, StringView type_name)
{
    for (const auto& c : comps) {
        if (c.type_name == type_name) {
            return true;
        }
    }
    return false;
}

template <typename T>
static void capture_fallback_comp(const World& world, Entity entity, CString type_name, Vector<ComponentSnapshot>& out)
{
    if (has_comp_snap(out, type_name)) {
        return;
    }
    if (auto comp = world.registry.try_get<T>(entity)) {
        out.push_back(ComponentSnapshot{
            .type_name     = type_name,
            .data          = make_ref<T>(*comp),
            .disabled      = world.registry.any_of<Disabled<T>>(entity),
            .payload_bytes = snapshot_bytes(*comp),
        });
    }
}

template <typename T>
static bool restore_fallback_comp(World& world, Entity entity, const ComponentSnapshot& snap, CString type_name)
{
    if (snap.type_name != type_name || !snap.data) {
        return false;
    }
    world.registry.emplace_or_replace<T>(entity, *static_cast<const T*>(snap.data.get()));
    if (snap.disabled) {
        world.registry.emplace_or_replace<Disabled<T>>(entity);
    } else {
        world.registry.remove<Disabled<T>>(entity);
    }
    return true;
}

static Vector<ComponentSnapshot> capture_entity_components(const World& world, Entity entity, const ScriptLayer* scripting)
{
    Vector<ComponentSnapshot> comps;
    if (scripting) {
        for (const auto& desc : scripting->get_components()) {
            if (!desc.name || !desc.has_component || !desc.snapshot) {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity))) {
                if (auto data = desc.snapshot(world, SceneNode(entity))) {
                    bool disabled = desc.is_disabled ? desc.is_disabled(world, SceneNode(entity)) : false;
                    auto bytes    = desc.payload_bytes(data);
                    comps.push_back(ComponentSnapshot{
                        .type_name     = desc.name,
                        .data          = std::move(data),
                        .disabled      = disabled,
                        .payload_bytes = bytes,
                    });
                }
            }
        }
    }

    capture_fallback_comp<TransformLocal>(world, entity, "TransformLocal", comps);
    capture_fallback_comp<Camera>(world, entity, "Camera", comps);
    capture_fallback_comp<CameraExposure>(world, entity, "CameraExposure", comps);
    capture_fallback_comp<FlyCamera>(world, entity, "FlyCamera", comps);
    capture_fallback_comp<OrbitCamera>(world, entity, "OrbitCamera", comps);
    capture_fallback_comp<PointLight>(world, entity, "PointLight", comps);
    capture_fallback_comp<SpotLight>(world, entity, "SpotLight", comps);
    capture_fallback_comp<DirectionalLight>(world, entity, "DirectionalLight", comps);
    capture_fallback_comp<SkyLight>(world, entity, "SkyLight", comps);
    capture_fallback_comp<Sun>(world, entity, "Sun", comps);
    capture_fallback_comp<VolumeMedium>(world, entity, "VolumeMedium", comps);
    capture_fallback_comp<Cloudscape>(world, entity, "Cloudscape", comps);
    capture_fallback_comp<Mesh>(world, entity, "Mesh", comps);
    return comps;
}

static void restore_entity_components(
    World&                           world,
    Entity                           entity,
    const Vector<ComponentSnapshot>& comps,
    const ScriptLayer*               scripting,
    bool                             strip_missing_components)
{
    if (strip_missing_components && scripting) {
        for (const auto& desc : scripting->get_components()) {
            if (!desc.name || !desc.has_component || !desc.remove_component) {
                continue;
            }
            if (StringView(desc.name) == "TransformLocal") {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity)) && !has_comp_snap(comps, desc.name)) {
                desc.remove_component(world, SceneNode(entity));
            }
        }
    }

    for (const auto& comp : comps) {
        if (!comp.data) {
            continue;
        }
        if (auto desc = find_comp_desc(scripting, comp.type_name); desc && desc->restore) {
            desc->restore(world, SceneNode(entity), comp.data);
            if (desc->set_disabled) {
                desc->set_disabled(world, SceneNode(entity), comp.disabled);
            }
            continue;
        }

        if (restore_fallback_comp<TransformLocal>(world, entity, comp, "TransformLocal")) continue;
        if (restore_fallback_comp<Camera>(world, entity, comp, "Camera")) continue;
        if (restore_fallback_comp<CameraExposure>(world, entity, comp, "CameraExposure")) continue;
        if (restore_fallback_comp<FlyCamera>(world, entity, comp, "FlyCamera")) continue;
        if (restore_fallback_comp<OrbitCamera>(world, entity, comp, "OrbitCamera")) continue;
        if (restore_fallback_comp<PointLight>(world, entity, comp, "PointLight")) continue;
        if (restore_fallback_comp<SpotLight>(world, entity, comp, "SpotLight")) continue;
        if (restore_fallback_comp<DirectionalLight>(world, entity, comp, "DirectionalLight")) continue;
        if (restore_fallback_comp<SkyLight>(world, entity, comp, "SkyLight")) continue;
        if (restore_fallback_comp<Sun>(world, entity, comp, "Sun")) continue;
        if (restore_fallback_comp<VolumeMedium>(world, entity, comp, "VolumeMedium")) continue;
        if (restore_fallback_comp<Cloudscape>(world, entity, comp, "Cloudscape")) continue;
        (void)restore_fallback_comp<Mesh>(world, entity, comp, "Mesh");
    }

    if (auto xform = world.registry.try_get<TransformLocal>(entity)) {
        xform->flags.set(TransformFlag::LOCAL_DIRTY);
    }
}

static SceneNode remap_scene_node_cb(void* user, SceneNode node)
{
    if (node.entity == entt::null || !user) {
        return node;
    }
    const auto& map = *static_cast<const HashMap<Entity, Entity>*>(user);
    auto        it  = map.find(node.entity);
    return (it != map.end()) ? SceneNode(it->second) : node;
}

PlaySession::~PlaySession()
{
    if (alive_token) {
        *alive_token = false;
    }
}

void PlaySession::bind(Application& app)
{
    app.get_services().add<PlaySession*>(this);

    if (auto scene_mgr = app.get_services().try_get<SceneManager*>()) {
        auto alive     = alive_token;
        auto scripting = app.get_services().try_get<ScriptLayer*>();
        auto clock     = app.get_services().try_get<FrameTimeContext*>();
        scene_mgr->on_loaded([this, alive, scene_mgr, scripting, clock](SceneInstanceID id) {
            if (!alive || !*alive) {
                return;
            }
            if (auto inst = scene_mgr->get_instance(id); inst && inst->is_active) {
                invalidate_snapshot();
                step_state = StepState::NONE;
                if (scripting && scripting->get_simulation_state() != SimulationState::EDIT) {
                    scripting->reset();
                    scripting->set_simulation_state(SimulationState::EDIT);
                }
                if (clock) {
                    clock->total_time = 0.0f;
                    clock->paused     = false;
                }
            }
        });
    }

    app.bind<AppEvent::UPDATE_PRE, &PlaySession::update_pre>(*this);
    app.bind<AppEvent::UPDATE_POST, &PlaySession::update_post>(*this);
}

void PlaySession::invalidate_snapshot()
{
    snapshot = {};
}

void PlaySession::register_entity_remapper(ComponentRemapper remapper)
{
    if (remapper) {
        custom_remappers.push_back(std::move(remapper));
    }
}

bool PlaySession::is_playing(const AppContext& context) const
{
    auto scripting = context.services.try_get<ScriptLayer*>();
    return scripting && scripting->get_simulation_state() == SimulationState::PLAY;
}

bool PlaySession::is_paused(const AppContext& context) const
{
    auto scripting = context.services.try_get<ScriptLayer*>();
    return scripting && scripting->get_simulation_state() == SimulationState::PAUSED;
}

usize PlaySession::retained_snapshot_bytes() const
{
    usize bytes = snapshot.entities.capacity() * sizeof(PlayEntityRecord) + snapshot.scene_instances.capacity() * sizeof(SceneInstance) + snapshot.selected_truth_ids.capacity() * sizeof(TruthID);
    for (const auto& inst : snapshot.scene_instances)
        bytes += inst.name.capacity() + inst.path.native().capacity() * sizeof(Path::value_type);
    for (const auto& rec : snapshot.entities) {
        bytes += rec.name.capacity() + rec.components.capacity() * sizeof(ComponentSnapshot);
        for (const auto& comp : rec.components)
            bytes += comp.type_name.capacity() + comp.payload_bytes;
    }
    return bytes;
}

bool PlaySession::start(AppContext& context, Entity preview_camera)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!scripting) {
        if (clock) {
            clock->paused = false;
        }
        return false;
    }

    SimulationState sim_state = scripting->get_simulation_state();
    step_state                = StepState::NONE;

    if (sim_state == SimulationState::PLAY) {
        return true;
    }

    if (sim_state == SimulationState::EDIT) {
        if (auto truth = context.services.try_get<EditorTruth*>()) {
            truth->cancel_modify();
        }
        auto t0       = std::chrono::steady_clock::now();
        snapshot      = capture(context, preview_camera);
        auto t1       = std::chrono::steady_clock::now();
        last_start_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    }

    if (clock) {
        clock->paused = false;
    }
    scripting->set_simulation_state(SimulationState::PLAY);
    return true;
}

bool PlaySession::pause(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    step_state = StepState::NONE;
    if (clock) {
        clock->paused = true;
    }
    if (scripting) {
        scripting->set_simulation_state(SimulationState::PAUSED);
        return true;
    }
    return false;
}

bool PlaySession::step_frame(AppContext& context, bool defer_to_post)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!scripting || scripting->get_simulation_state() != SimulationState::PAUSED) {
        return false;
    }

    if (defer_to_post) {
        step_state = StepState::REQUESTED;
    } else {
        step_state = StepState::ARMED;
        if (clock) {
            clock->paused = false;
        }
        scripting->set_simulation_state(SimulationState::PLAY);
    }
    return true;
}

bool PlaySession::stop(AppContext& context, Entity* out_preview_camera)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    step_state = StepState::NONE;

    if (snapshot.active) {
        auto t0 = std::chrono::steady_clock::now();
        (void)restore(context, snapshot, out_preview_camera, &custom_remappers);
        auto t1      = std::chrono::steady_clock::now();
        last_stop_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        snapshot     = {};
    }

    if (clock) {
        clock->total_time = 0.0f;
        clock->paused     = false;
    }
    if (scripting) {
        scripting->reset();
        scripting->set_simulation_state(SimulationState::EDIT);
        return true;
    }
    return false;
}

void PlaySession::update_pre(AppContext&)
{
    if (step_state == StepState::ARMED) {
        step_state = StepState::EXECUTING;
    }
}

void PlaySession::update_post(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    if (step_state == StepState::EXECUTING) {
        step_state = StepState::NONE;
        if (clock) {
            clock->paused = true;
        }
        if (scripting) {
            scripting->set_simulation_state(SimulationState::PAUSED);
        }
    } else if (step_state == StepState::REQUESTED) {
        step_state = StepState::ARMED;
        if (clock) {
            clock->paused = false;
        }
        if (scripting) {
            scripting->set_simulation_state(SimulationState::PLAY);
        }
    }
}

PlayWorldSnapshot PlaySession::capture(AppContext& context, Entity preview_camera)
{
    PlayWorldSnapshot snap{};
    auto              world     = context.services.try_get<World*>();
    auto              scene_mgr = context.services.try_get<SceneManager*>();
    auto              scripting = context.services.try_get<ScriptLayer*>();
    auto              truth     = context.services.try_get<EditorTruth*>();
    if (!world) {
        return snap;
    }

    snap.active    = true;
    snap.was_dirty = scene_mgr ? scene_mgr->is_dirty() : false;

    HashMap<Entity, SceneInstanceID> root_to_instance;
    if (scene_mgr) {
        snap.scene_instances = scene_mgr->get_instances();
        for (const auto& inst : snap.scene_instances) {
            if (inst.root.entity != entt::null && world->registry.valid(inst.root.entity)) {
                root_to_instance[inst.root.entity] = inst.id;
            }
            if (inst.is_active) {
                snap.active_instance_id = inst.id;
                snap.active_root_entity = inst.root.entity;
            }
        }
    }

    // Single-pass pre-order traversal: captures every entity once
    // with its parent, exact sibling position, owning SceneInstanceID, and components (B5).
    HashSet<Entity> visited;
    auto            visit_subtree = [&](auto& self, Entity entity, Entity parent_entity, bool is_active_root, SceneInstanceID owner = INVALID_SCENE_INSTANCE) -> void {
        if (entity == entt::null || !world->registry.valid(entity)) {
            return;
        }
        if (!visited.insert(entity).second) {
            return;
        }

        PlayEntityRecord rec{};
        rec.original_entity = entity;
        rec.original_parent = parent_entity;
        rec.truth_id        = truth ? truth->id_of(entity) : INVALID_TRUTH_ID;
        rec.is_active_root  = is_active_root;
        if (auto it = root_to_instance.find(entity); it != root_to_instance.end()) {
            owner = it->second;
        }
        rec.owning_instance_id = owner;
        if (auto nn = world->registry.try_get<NodeName>(entity)) {
            rec.name = nn->name;
        } else {
            rec.name = "Entity";
        }
        // Keep a fallback copy if Play explicitly destroys a persistent entity.
        rec.persistent = !is_active_root && world->registry.any_of<DontDestroyOnLoad>(entity);
        rec.components = capture_entity_components(*world, entity, scripting);
        snap.entities.push_back(std::move(rec));

        if (auto children = world->registry.try_get<Children>(entity)) {
            for (auto child : children->nodes) {
                self(self, child.entity, entity, false, owner);
            }
        }
    };

    // 1. Active scene root + its entire hierarchy (including any nested/interleaved additive roots in exact sibling order)
    if (snap.active_root_entity != entt::null && world->registry.valid(snap.active_root_entity)) {
        visit_subtree(visit_subtree, snap.active_root_entity, entt::null, true);
    }

    // 2. Any top-level (rootless) additive scene roots not already visited under active_root
    for (const auto& inst : snap.scene_instances) {
        if (inst.root.entity != entt::null && world->registry.valid(inst.root.entity) && !visited.contains(inst.root.entity)) {
            Entity parent_ent = entt::null;
            if (auto p = world->registry.try_get<Parent>(inst.root.entity)) {
                parent_ent = p->node.entity;
            }
            visit_subtree(visit_subtree, inst.root.entity, parent_ent, false);
        }
    }

    // 3. Any remaining top-level entities outside managed scene roots
    for (auto entity : world->registry.view<entt::entity>()) {
        if (visited.contains(entity)) {
            continue;
        }
        if (!world->registry.any_of<Parent>(entity)) {
            visit_subtree(visit_subtree, entity, entt::null, false);
        }
    }

    if (truth) {
        for (Entity sel_ent : get_selected_entities(context)) {
            TruthID id = truth->find_id(sel_ent);
            if (id != INVALID_TRUTH_ID) {
                snap.selected_truth_ids.push_back(id);
            }
        }
        if (preview_camera != entt::null && world->registry.valid(preview_camera)) {
            snap.preview_camera_truth_id = truth->find_id(preview_camera);
        }
    }

    return snap;
}

bool PlaySession::restore(
    AppContext&                      context,
    const PlayWorldSnapshot&         snap,
    Entity*                          out_preview_camera,
    const Vector<ComponentRemapper>* extra_remappers)
{
    if (!snap.active) {
        return false;
    }

    auto world     = context.services.try_get<World*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    auto tree      = context.services.try_get<SceneTree*>();
    if (!world) {
        return false;
    }

    if (tree) tree->begin_batch();

    // Unlink persistent roots before unloading or recursively destroying their parents.
    Vector<Entity> survivors;
    for (auto e : world->registry.view<DontDestroyOnLoad, Parent>()) {
        Entity parent = world->registry.get<Parent>(e).node.entity;
        while (world->registry.valid(parent) && !world->registry.any_of<DontDestroyOnLoad>(parent)) {
            auto next = world->registry.try_get<Parent>(parent);
            parent    = next ? next->node.entity : entt::null;
        }
        if (!world->registry.valid(parent)) survivors.push_back(e);
    }
    for (auto e : survivors)
        world->del_child(world->registry.get<Parent>(e).node, SceneNode(e));

    // 1. Unload any additive scenes spawned during Play so SceneManager retains no dangling instances (R2).
    if (scene_mgr) {
        HashSet<SceneInstanceID> pre_play_ids;
        for (const auto& inst : snap.scene_instances) {
            pre_play_ids.insert(inst.id);
        }
        for (const auto& inst : scene_mgr->get_instances()) {
            if (!inst.is_active && !pre_play_ids.contains(inst.id)) {
                (void)scene_mgr->unload(inst.id);
            }
        }
    }

    SceneNode active_root = resolve_active_root(context);
    if (active_root.entity == entt::null && snap.active_root_entity != entt::null && world->registry.valid(snap.active_root_entity)) {
        active_root = SceneNode(snap.active_root_entity);
    }

    // 2. Destroy all non-persistent children under active_root (preserving DontDestroyOnLoad)
    if (active_root.entity != entt::null && world->registry.valid(active_root.entity)) {
        if (auto children = world->registry.try_get<Children>(active_root.entity)) {
            // Detach the sibling list once so destroy_tree does not shift it for each child.
            auto nodes_copy = std::move(children->nodes);
            children->nodes.clear();
            for (auto child : nodes_copy) {
                if (child.entity != entt::null && world->registry.valid(child.entity) &&
                    !world->registry.any_of<DontDestroyOnLoad>(child.entity)) {
                    world->destroy_tree(child);
                }
            }
        }
    }

    // 3. Destroy any remaining non-persistent rootless entities (including runtime-spawned & old additive roots)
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

    // 4. Recreate every captured entity ONCE in pre-order (parents before children, preserving exact sibling order)
    HashMap<Entity, Entity> old_to_new;
    old_to_new.reserve(snap.entities.size());
    Vector<Entity> restored_entities;
    restored_entities.reserve(snap.entities.size());

    HashMap<Entity, Children> retained_order;
    // Preserve identity mapping for surviving DontDestroyOnLoad entities
    for (auto entity : world->registry.view<DontDestroyOnLoad>()) {
        old_to_new[entity] = entity;
    }

    for (const auto& rec : snap.entities) {
        Entity restored = entt::null;
        if (rec.is_active_root && active_root.entity != entt::null && world->registry.valid(active_root.entity)) {
            restored = active_root.entity;
            world->set_name(SceneNode(restored), rec.name);
            restore_entity_components(*world, restored, rec.components, scripting, true);
        } else {
            String name = rec.name.empty() ? String("Node") : rec.name;
            // Surviving persistent roots and their live descendants keep runtime state.
            if (world->registry.valid(rec.original_entity)) {
                restored = rec.original_entity;
                if (world->registry.any_of<Children>(restored)) retained_order.try_emplace(restored);
            } else {
                restored = world->create(name);
                if (rec.persistent) world->registry.emplace<DontDestroyOnLoad>(restored);
                restore_entity_components(*world, restored, rec.components, scripting, false);
            }

            if (rec.original_parent != entt::null) {
                auto pit = old_to_new.find(rec.original_parent);
                if (pit != old_to_new.end() && pit->second != entt::null && world->registry.valid(pit->second)) {
                    world->add_child(SceneNode(pit->second), SceneNode(restored));
                    if (auto it = retained_order.find(pit->second); it != retained_order.end()) {
                        it->second.nodes.push_back(SceneNode(restored));
                    }
                }
            }
        }

        if (truth && rec.truth_id != INVALID_TRUTH_ID) {
            truth->rebind_entity(rec.truth_id, restored);
        }
        old_to_new[rec.original_entity] = restored;
        restored_entities.push_back(restored);
    }

    // A recreated child can precede a surviving sibling. Restore each retained
    // list once, keeping runtime-only children in their relative order at the end.
    for (auto& [parent, order] : retained_order) {
        const auto& live = world->registry.get<Children>(parent).nodes;
        if (live.size() != order.nodes.size()) {
            HashSet<Entity> captured;
            for (auto child : order.nodes)
                captured.insert(child.entity);
            for (auto child : live) {
                if (!captured.contains(child.entity)) order.nodes.push_back(child);
            }
        }
        world->registry.replace<Children>(parent, std::move(order));
    }

    // 5. Reconcile ALL pre-Play SceneInstance records (including additive instances removed during Play, B5)
    if (scene_mgr) {
        for (const auto& inst : snap.scene_instances) {
            SceneInstance restored_inst = inst;
            auto          it            = old_to_new.find(inst.root.entity);
            if (it != old_to_new.end() && it->second != entt::null && world->registry.valid(it->second)) {
                restored_inst.root = SceneNode(it->second);
                scene_mgr->restore_instance_record(restored_inst);
            }
        }
    }

    // 6. Remap cross-entity references across all restored entities (B5)
    EntityRemapFn remap_fn = [&old_to_new](Entity old_e) -> Entity {
        if (old_e == entt::null) {
            return entt::null;
        }
        auto it = old_to_new.find(old_e);
        return (it != old_to_new.end()) ? it->second : old_e;
    };

    for (Entity restored : restored_entities) {
        if (restored == entt::null || !world->registry.valid(restored)) {
            continue;
        }
        if (scripting) {
            for (const auto& desc : scripting->get_components()) {
                if (desc.remap_entities && desc.has_component && desc.has_component(*world, SceneNode(restored))) {
                    desc.remap_entities(*world, SceneNode(restored), &remap_scene_node_cb, &old_to_new);
                }
            }
        }
        if (extra_remappers) {
            for (const auto& remapper : *extra_remappers) {
                if (remapper) {
                    remapper(*world, restored, remap_fn);
                }
            }
        }
    }

    if (tree) {
        tree->end_batch();
        tree->update();
    }

    // 7. Restore selection, preview camera, and dirty flag
    Vector<Entity> restored_selection;
    if (truth) {
        for (TruthID id : snap.selected_truth_ids) {
            Entity e = truth->entity_of(id);
            if (e != entt::null && world->registry.valid(e)) {
                restored_selection.push_back(e);
            }
        }
    }
    select_entities(context, restored_selection);

    if (out_preview_camera) {
        Entity restored_cam = entt::null;
        if (truth && snap.preview_camera_truth_id != INVALID_TRUTH_ID) {
            Entity candidate = truth->entity_of(snap.preview_camera_truth_id);
            if (candidate != entt::null && world->registry.valid(candidate) && world->registry.any_of<Camera>(candidate)) {
                restored_cam = candidate;
            }
        }
        *out_preview_camera = restored_cam;
    }

    if (scene_mgr) {
        scene_mgr->set_dirty(snap.was_dirty);
    }

    return true;
}
