#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "EditorTruth.h"
#include "Panels/HierarchyView.h"

using namespace lyra;

static usize find_sibling_index(const World& world, Entity parent, Entity child)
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

static void insert_child_at(World& world, Entity parent, Entity child, usize index)
{
    world.insert_child(SceneNode(parent), SceneNode(child), index);
}

static void unlink_from_parent(World& world, Entity entity)
{
    auto parent = world.registry.try_get<Parent>(entity);
    if (!parent) {
        return;
    }

    Entity parent_entity = parent->node.entity;
    world.del_child(SceneNode(parent_entity), SceneNode(entity));
}

static void mark_transform_dirty(World& world, Entity entity)
{
    if (auto xform = world.registry.try_get<TransformLocal>(entity)) {
        xform->flags.set(TransformFlag::LOCAL_DIRTY);
    }
}

static void restore_component(World& world, SceneNode node, const ComponentSnapshot& snap, const ComponentDescriptor* desc)
{
    if (!snap.data) {
        return;
    }

    if (desc && desc->restore) {
        desc->restore(world, node, snap.data);
        if (desc->set_disabled) {
            desc->set_disabled(world, node, snap.disabled);
        }
        return;
    }

    if (snap.type_name == "TransformLocal") {
        world.add_component<TransformLocal>(node, *static_cast<const TransformLocal*>(snap.data.get()));
        if (snap.disabled) {
            world.registry.emplace_or_replace<Disabled<TransformLocal>>(node.entity);
        } else {
            world.registry.remove<Disabled<TransformLocal>>(node.entity);
        }
    }
}

static bool has_snapshot_component(const Vector<ComponentSnapshot>& comps, StringView type_name)
{
    for (const auto& c : comps) {
        if (c.type_name == type_name) {
            return true;
        }
    }
    return false;
}

EditorTruth::EditorTruth(usize max_history)
    : max_history(max_history > 0 ? max_history : 1)
{
}

EditorTruth::~EditorTruth()
{
    if (alive_token) {
        *alive_token = false;
    }
}

void EditorTruth::bind(AppContext& context)
{
    bound_scene_mgr = context.services.try_get<SceneManager*>();
    bound_scripting = context.services.try_get<ScriptLayer*>();

    if (bound_scene_mgr) {
        auto alive = alive_token;
        bound_scene_mgr->on_loaded([this, alive](SceneInstanceID id) {
            if (!alive || !*alive || !bound_scene_mgr) {
                return;
            }
            if (auto inst = bound_scene_mgr->get_instance(id); inst && inst->is_active) {
                reset();
            }
        });
    }
}

void EditorTruth::reset()
{
    truth_to_entity.clear();
    entity_to_truth.clear();
    history.clear();
    cursor               = 0;
    saved_cursor         = 0;
    transaction_depth    = 0;
    total_retained_bytes = 0;
    active_transaction.reset();
    pending_modify.reset();
}

void EditorTruth::mark_saved()
{
    saved_cursor = cursor;
    sync_dirty_flag();
}

void EditorTruth::invalidate_saved_state()
{
    saved_cursor = std::nullopt;
    sync_dirty_flag();
}

TruthID EditorTruth::id_of(Entity entity)
{
    if (entity == entt::null) {
        return INVALID_TRUTH_ID;
    }

    auto it = entity_to_truth.find(entity);
    if (it != entity_to_truth.end()) {
        return it->second;
    }

    TruthID id              = next_id++;
    entity_to_truth[entity] = id;
    truth_to_entity[id]     = entity;
    return id;
}

TruthID EditorTruth::find_id(Entity entity) const
{
    auto it = entity_to_truth.find(entity);
    return (it != entity_to_truth.end()) ? it->second : INVALID_TRUTH_ID;
}

Entity EditorTruth::entity_of(TruthID id) const
{
    if (id == INVALID_TRUTH_ID) {
        return entt::null;
    }
    auto it = truth_to_entity.find(id);
    return (it != truth_to_entity.end()) ? it->second : entt::null;
}

void EditorTruth::rebind_entity(TruthID id, Entity entity)
{
    if (id == INVALID_TRUTH_ID || entity == entt::null) {
        return;
    }

    if (auto old_ent = truth_to_entity.find(id); old_ent != truth_to_entity.end()) {
        entity_to_truth.erase(old_ent->second);
    }
    if (auto old_id = entity_to_truth.find(entity); old_id != entity_to_truth.end()) {
        truth_to_entity.erase(old_id->second);
    }

    truth_to_entity[id]     = entity;
    entity_to_truth[entity] = id;
    if (id >= next_id) {
        next_id = id + 1;
    }
}

EntitySnapshot EditorTruth::capture_entity(const World& world, Entity entity, const ScriptLayer* scripting, Optional<usize> sibling)
{
    EntitySnapshot snap;
    if (entity == entt::null || !world.registry.valid(entity)) {
        return snap;
    }

    ++metric_entity_captures;
    snap.id = id_of(entity);

    if (auto parent = world.registry.try_get<Parent>(entity)) {
        if (parent->node.entity != entt::null && world.registry.valid(parent->node.entity)) {
            snap.parent        = id_of(parent->node.entity);
            snap.sibling_index = sibling ? *sibling : find_sibling_index(world, parent->node.entity, entity);
        }
    }

    if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
        snap.name = name_comp->name;
    }

    bool has_transform_snap = false;

    auto layer = resolve_scripting(scripting);
    if (layer) {
        for (const auto& desc : layer->get_components()) {
            if (!desc.name || !desc.has_component || !desc.snapshot) {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity))) {
                if (auto data = desc.snapshot(world, SceneNode(entity))) {
                    if (StringView(desc.name) == "TransformLocal") {
                        has_transform_snap = true;
                    }
                    bool  disabled = desc.is_disabled ? desc.is_disabled(world, SceneNode(entity)) : false;
                    usize bytes    = desc.payload_bytes(data);
                    metric_copied_bytes += bytes;
                    snap.components.push_back(ComponentSnapshot{
                        .type_name     = desc.name,
                        .data          = std::move(data),
                        .disabled      = disabled,
                        .payload_bytes = bytes,
                    });
                }
            }
        }
    }

    if (!has_transform_snap && world.any_of<TransformLocal>(SceneNode(entity))) {
        constexpr usize xform_bytes = sizeof(TransformLocal);
        metric_copied_bytes += xform_bytes;
        snap.components.push_back(ComponentSnapshot{
            .type_name     = "TransformLocal",
            .data          = make_component_snapshot(world.get_component<TransformLocal>(SceneNode(entity))),
            .payload_bytes = xform_bytes,
        });
    }

    return snap;
}

ComponentSnapshot EditorTruth::capture_single_component(
    const World&       world,
    Entity             entity,
    StringView         type_name,
    const ScriptLayer* scripting,
    bool&              out_present)
{
    ComponentSnapshot snap{};
    snap.type_name = String(type_name);
    out_present    = false;

    if (entity == entt::null || !world.registry.valid(entity)) {
        return snap;
    }

    if (type_name == "TransformLocal") {
        if (auto t = world.registry.try_get<TransformLocal>(entity)) {
            out_present        = true;
            snap.data          = make_component_snapshot(*t);
            snap.disabled      = world.any_of<Disabled<TransformLocal>>(entity);
            snap.payload_bytes = sizeof(TransformLocal);
            metric_copied_bytes += snap.payload_bytes;
        }
        return snap;
    }

    if (auto desc = find_descriptor(type_name, scripting)) {
        if (desc->has_component && desc->snapshot && desc->has_component(world, SceneNode(entity))) {
            snap.data          = desc->snapshot(world, SceneNode(entity));
            snap.disabled      = desc->is_disabled ? desc->is_disabled(world, SceneNode(entity)) : false;
            snap.payload_bytes = desc->payload_bytes(snap.data);
            out_present        = static_cast<bool>(snap.data);
            if (out_present) {
                metric_copied_bytes += snap.payload_bytes;
            }
        }
    }
    return snap;
}

void EditorTruth::record_create_subtree(const World& world, Entity root, String label, const ScriptLayer* scripting)
{
    if (root == entt::null || !world.registry.valid(root)) {
        return;
    }

    TruthTransaction tx;
    tx.label = std::move(label);
    collect_create_ops(world, root, scripting, tx.ops);
    commit(std::move(tx));
}

void EditorTruth::destroy_subtree_recorded(World& world, Entity root, String label, const ScriptLayer* scripting)
{
    if (root == entt::null || !world.registry.valid(root)) {
        return;
    }

    TruthTransaction tx;
    tx.label = std::move(label);
    collect_destroy_ops(world, root, scripting, tx.ops);

    unlink_from_parent(world, root);
    for (const auto& op : tx.ops) {
        destroy_entity_by_id(world, op.before.id);
    }

    commit(std::move(tx));
}

void EditorTruth::destroy_children_recorded(World& world, Entity parent, String label, const ScriptLayer* scripting)
{
    if (parent == entt::null || !world.registry.valid(parent)) {
        return;
    }

    auto children = world.registry.try_get<Children>(parent);
    if (!children || children->nodes.empty()) {
        return;
    }

    auto nodes = children->nodes;

    TruthTransaction tx;
    tx.label = std::move(label);

    // iterate children in reverse so reverse Undo restores them in original 0..N-1 order
    for (usize i = nodes.size(); i > 0; --i) {
        const auto& child = nodes[i - 1];
        if (child.entity != entt::null && world.registry.valid(child.entity)) {
            collect_destroy_ops(world, child.entity, scripting, tx.ops, i - 1);
        }
    }

    if (tx.ops.empty()) {
        return;
    }

    for (const auto& op : tx.ops) {
        destroy_entity_by_id(world, op.before.id);
    }
    world.registry.remove<Children>(parent);

    commit(std::move(tx));
}

void EditorTruth::begin_modify(const World& world, Entity entity, String label, const ScriptLayer* scripting)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    pending_modify = PendingModify{
        .is_component_delta = false,
        .label              = std::move(label),
        .before             = capture_entity(world, entity, scripting),
    };
}

void EditorTruth::begin_modify_component(
    const World&       world,
    Entity             entity,
    StringView         component_name,
    ComponentData      before_component,
    String             label,
    const ScriptLayer* scripting)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    // S3: Record component-scoped delta without scanning or copying unrelated components.
    ComponentDelta delta{};
    delta.entity_id      = id_of(entity);
    delta.component_name = String(component_name);

    if (before_component) {
        auto  desc       = find_descriptor(component_name, scripting);
        usize comp_bytes = (component_name == "TransformLocal")
                               ? sizeof(TransformLocal)
                               : (desc ? desc->payload_bytes(before_component) : 0u);
        bool  disabled   = (component_name == "TransformLocal")
                               ? world.any_of<Disabled<TransformLocal>>(entity)
                               : ((desc && desc->is_disabled) ? desc->is_disabled(world, SceneNode(entity)) : false);
        delta.had_before = true;
        delta.before     = ComponentSnapshot{
            .type_name     = String(component_name),
            .data          = std::move(before_component),
            .disabled      = disabled,
            .payload_bytes = comp_bytes,
        };
        metric_copied_bytes += comp_bytes;
    } else {
        delta.before = capture_single_component(world, entity, component_name, scripting, delta.had_before);
    }

    pending_modify = PendingModify{
        .is_component_delta = true,
        .label              = std::move(label),
        .delta              = std::move(delta),
    };
}

bool EditorTruth::is_component_delta_noop(const ComponentDelta& delta, const ComponentDescriptor* desc)
{
    if (!delta.had_before && !delta.has_after) return true;
    if (!delta.had_before || !delta.has_after) return false;
    if (delta.before.disabled != delta.after.disabled) return false;
    if (delta.component_name == "TransformLocal") {
        if (!delta.before.data || !delta.after.data) return delta.before.data == delta.after.data;
        const auto& a = *static_cast<const TransformLocal*>(delta.before.data.get());
        const auto& b = *static_cast<const TransformLocal*>(delta.after.data.get());
        return a.position == b.position && a.rotation == b.rotation && a.scale == b.scale;
    }
    return desc && desc->snapshots_equal && desc->snapshots_equal(delta.before.data, delta.after.data);
}

bool EditorTruth::end_modify(const World& world, Entity entity, const ScriptLayer* scripting)
{
    if (!pending_modify.has_value()) {
        return false;
    }

    auto pending = std::move(*pending_modify);
    pending_modify.reset();

    if (entity == entt::null || !world.registry.valid(entity)) {
        return false;
    }

    TruthTransaction tx;
    tx.label = std::move(pending.label);
    if (pending.is_component_delta) {
        pending.delta.after = capture_single_component(world, entity, pending.delta.component_name, scripting, pending.delta.has_after);
        if (is_component_delta_noop(pending.delta, find_descriptor(pending.delta.component_name, scripting))) {
            return false;
        }
        tx.ops.push_back(TruthOp{
            .kind  = TruthOpKind::MODIFY_COMPONENT,
            .delta = std::move(pending.delta),
        });
    } else {
        tx.ops.push_back(TruthOp{
            .kind   = TruthOpKind::MODIFY_ENTITY,
            .before = std::move(pending.before),
            .after  = capture_entity(world, entity, scripting),
        });
    }
    commit(std::move(tx));
    return true;
}

void EditorTruth::cancel_modify()
{
    pending_modify.reset();
}

void EditorTruth::begin_transaction(String label)
{
    if (transaction_depth == 0) {
        active_transaction = TruthTransaction{
            .label = std::move(label),
            .ops   = {},
        };
    }
    ++transaction_depth;
}

void EditorTruth::end_transaction()
{
    if (transaction_depth == 0) {
        return;
    }

    --transaction_depth;
    if (transaction_depth == 0 && active_transaction.has_value()) {
        auto tx = std::move(*active_transaction);
        active_transaction.reset();
        commit(std::move(tx));
    }
}

usize EditorTruth::estimate_transaction_bytes(const TruthTransaction& tx)
{
    auto snapshot_bytes = [](const EntitySnapshot& s) -> usize {
        usize total = s.name.capacity() + s.components.capacity() * sizeof(ComponentSnapshot);
        for (const auto& c : s.components) {
            total += c.type_name.capacity() + c.payload_bytes;
        }
        return total;
    };

    usize total = sizeof(TruthTransaction) + tx.label.capacity() + tx.ops.capacity() * sizeof(TruthOp);
    for (const auto& op : tx.ops) {
        if (op.kind == TruthOpKind::MODIFY_COMPONENT) {
            total += op.delta.component_name.capacity() +
                     op.delta.before.type_name.capacity() + op.delta.before.payload_bytes +
                     op.delta.after.type_name.capacity() + op.delta.after.payload_bytes;
        } else {
            total += snapshot_bytes(op.before) + snapshot_bytes(op.after);
        }
    }
    return total;
}

void EditorTruth::recompute_retained_bytes()
{
    usize sum = 0;
    for (const auto& tx : history) {
        sum += tx.retained_bytes;
    }
    total_retained_bytes = sum;
}

void EditorTruth::enforce_history_limits()
{
    usize evict_count = 0;
    // Keep the undo/redo chain contiguous around the current state.
    while (history.size() - evict_count > max_history || total_retained_bytes > max_bytes) {
        if (cursor - evict_count >= history.size() - cursor && evict_count < cursor) {
            total_retained_bytes -= history[evict_count++].retained_bytes;
        } else {
            total_retained_bytes -= history.back().retained_bytes;
            history.pop_back();
            if (saved_cursor && *saved_cursor > history.size()) saved_cursor.reset();
        }
    }

    if (evict_count > 0) {
        history.erase(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(evict_count));
        cursor = (cursor > evict_count) ? (cursor - evict_count) : 0;
        if (saved_cursor.has_value()) {
            if (*saved_cursor >= evict_count) {
                *saved_cursor -= evict_count;
            } else {
                saved_cursor = std::nullopt;
            }
        }
    }
}

void EditorTruth::commit(TruthTransaction transaction)
{
    if (transaction.ops.empty() || !is_edit_mode()) {
        return;
    }

    if (transaction_depth > 0 && active_transaction.has_value()) {
        for (auto& op : transaction.ops) {
            active_transaction->ops.push_back(std::move(op));
        }
        return;
    }

    if (cursor < history.size()) {
        if (saved_cursor.has_value() && *saved_cursor > cursor) {
            saved_cursor = std::nullopt;
        }
        history.resize(cursor);
        recompute_retained_bytes();
    }

    transaction.retained_bytes = estimate_transaction_bytes(transaction);

    // Oversized transaction exceeds entire byte budget: evict prior history, invalidate saved checkpoint,
    // and drop the oversized entry so retained_memory_bytes() strictly honors max_bytes (S4).
    if (transaction.retained_bytes > max_bytes) {
        history.clear();
        cursor               = 0;
        total_retained_bytes = 0;
        saved_cursor         = std::nullopt;
        sync_dirty_flag();
        return;
    }

    total_retained_bytes += transaction.retained_bytes;
    history.push_back(std::move(transaction));
    ++cursor;

    enforce_history_limits();
    sync_dirty_flag();
}

bool EditorTruth::undo(World& world, SceneTree* hierarchy, const ScriptLayer* scripting)
{
    if (!can_undo()) {
        return false;
    }

    pending_modify.reset();
    transaction_depth = 0;
    active_transaction.reset();
    --cursor;
    const auto& tx = history[cursor];

    // Pass 1: recreate/destroy entities and restore components; defer ordered parent/sibling links.
    Vector<PendingAttachment> pending_attachments;
    for (auto it = tx.ops.rbegin(); it != tx.ops.rend(); ++it) {
        const auto& op = *it;
        switch (op.kind) {
            case TruthOpKind::CREATE_ENTITY:
                destroy_entity_by_id(world, op.after.id);
                break;
            case TruthOpKind::DESTROY_ENTITY:
                recreate_entity(world, op.before, scripting, &pending_attachments);
                break;
            case TruthOpKind::MODIFY_ENTITY:
                apply_entity_snapshot(world, op.before, scripting, &pending_attachments);
                break;
            case TruthOpKind::MODIFY_COMPONENT:
                apply_component_delta(world, op.delta, false, scripting);
                break;
        }
    }

    // Pass 2: attach entities in exact replay order (parents are guaranteed to exist from Pass 1,
    // and sequential ops invert step-by-step in exact reverse order).
    apply_pending_attachments(world, pending_attachments);

    if (hierarchy) {
        hierarchy->update();
    }

    sync_dirty_flag();
    return true;
}

bool EditorTruth::redo(World& world, SceneTree* hierarchy, const ScriptLayer* scripting)
{
    if (!can_redo()) {
        return false;
    }

    pending_modify.reset();
    transaction_depth = 0;
    active_transaction.reset();
    const auto& tx = history[cursor];
    ++cursor;

    Vector<PendingAttachment> pending_attachments;
    for (const auto& op : tx.ops) {
        switch (op.kind) {
            case TruthOpKind::CREATE_ENTITY:
                recreate_entity(world, op.after, scripting, &pending_attachments);
                break;
            case TruthOpKind::DESTROY_ENTITY:
                destroy_entity_by_id(world, op.before.id);
                break;
            case TruthOpKind::MODIFY_ENTITY:
                apply_entity_snapshot(world, op.after, scripting, &pending_attachments);
                break;
            case TruthOpKind::MODIFY_COMPONENT:
                apply_component_delta(world, op.delta, true, scripting);
                break;
        }
    }

    apply_pending_attachments(world, pending_attachments);

    if (hierarchy) {
        hierarchy->update();
    }

    sync_dirty_flag();
    return true;
}

bool EditorTruth::undo(AppContext& context)
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return false;
    }

    auto scripting = context.services.try_get<ScriptLayer*>();
    if (scripting && scripting->get_simulation_state() != SimulationState::EDIT) {
        return false;
    }

    auto hierarchy = context.services.try_get<SceneTree*>();
    bool ok        = undo(*world, hierarchy, scripting);

    if (ok) {
        if (auto selection = context.services.try_get<HierarchyView::Selection*>()) {
            if (selection->node.entity != entt::null && !world->registry.valid(selection->node.entity)) {
                selection->node = SceneNode{};
            }
        }
    }
    return ok;
}

bool EditorTruth::redo(AppContext& context)
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return false;
    }

    auto scripting = context.services.try_get<ScriptLayer*>();
    if (scripting && scripting->get_simulation_state() != SimulationState::EDIT) {
        return false;
    }

    auto hierarchy = context.services.try_get<SceneTree*>();
    bool ok        = redo(*world, hierarchy, scripting);

    if (ok) {
        if (auto selection = context.services.try_get<HierarchyView::Selection*>()) {
            if (selection->node.entity != entt::null && !world->registry.valid(selection->node.entity)) {
                selection->node = SceneNode{};
            }
        }
    }
    return ok;
}

bool EditorTruth::is_edit_mode() const
{
    return !bound_scripting || bound_scripting->get_simulation_state() == SimulationState::EDIT;
}

StringView EditorTruth::undo_label() const
{
    if (!can_undo()) {
        return {};
    }
    return history[cursor - 1].label;
}

StringView EditorTruth::redo_label() const
{
    if (!can_redo()) {
        return {};
    }
    return history[cursor].label;
}

void EditorTruth::set_max_history(usize limit)
{
    max_history = (limit > 0) ? limit : 1;
    enforce_history_limits();
    sync_dirty_flag();
}

void EditorTruth::set_max_history_bytes(usize byte_budget)
{
    max_bytes = (byte_budget > 0) ? byte_budget : 1;
    enforce_history_limits();
    sync_dirty_flag();
}

void EditorTruth::apply_component_delta(World& world, const ComponentDelta& delta, bool apply_after, const ScriptLayer* scripting)
{
    Entity entity = entity_of(delta.entity_id);
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    const bool               present = apply_after ? delta.has_after : delta.had_before;
    const ComponentSnapshot& snap    = apply_after ? delta.after : delta.before;
    const auto               desc    = find_descriptor(delta.component_name, scripting);

    if (present && snap.data) {
        restore_component(world, SceneNode(entity), snap, desc);
        if (delta.component_name == "TransformLocal") {
            mark_transform_dirty(world, entity);
        }
    } else if (!present && desc && desc->remove_component && delta.component_name != "TransformLocal") {
        desc->remove_component(world, SceneNode(entity));
    }
}

const ScriptLayer* EditorTruth::resolve_scripting(const ScriptLayer* override_layer) const
{
    return override_layer ? override_layer : bound_scripting;
}

const ComponentDescriptor* EditorTruth::find_descriptor(StringView type_name, const ScriptLayer* scripting) const
{
    auto layer = resolve_scripting(scripting);
    if (!layer) {
        return nullptr;
    }

    for (const auto& desc : layer->get_components()) {
        if (desc.name && StringView(desc.name) == type_name) {
            return &desc;
        }
    }
    return nullptr;
}

void EditorTruth::sync_dirty_flag() const
{
    if (bound_scene_mgr) {
        bound_scene_mgr->set_dirty(!is_at_saved_state());
    }
}

void EditorTruth::collect_create_ops(const World& world, Entity entity, const ScriptLayer* scripting, Vector<TruthOp>& ops, Optional<usize> sibling)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    // pre-order: parent before children (forward Redo creates parent first, reverse Undo destroys children first)
    ops.push_back(TruthOp{
        .kind  = TruthOpKind::CREATE_ENTITY,
        .after = capture_entity(world, entity, scripting, sibling),
    });

    if (auto children = world.registry.try_get<Children>(entity)) {
        for (usize i = 0; i < children->nodes.size(); ++i) {
            collect_create_ops(world, children->nodes[i].entity, scripting, ops, i);
        }
    }
}

void EditorTruth::collect_destroy_ops(const World& world, Entity entity, const ScriptLayer* scripting, Vector<TruthOp>& ops, Optional<usize> sibling)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    // post-order with children in reverse: reverse Undo recreates parent first and children in 0..N-1 order
    if (auto children = world.registry.try_get<Children>(entity)) {
        for (usize i = children->nodes.size(); i > 0; --i) {
            collect_destroy_ops(world, children->nodes[i - 1].entity, scripting, ops, i - 1);
        }
    }

    ops.push_back(TruthOp{
        .kind   = TruthOpKind::DESTROY_ENTITY,
        .before = capture_entity(world, entity, scripting, sibling),
    });
}

Entity EditorTruth::recreate_entity(World& world, const EntitySnapshot& snap, const ScriptLayer* scripting, Vector<PendingAttachment>* deferred_attachments)
{
    Entity entity = world.create(snap.name);

    if (snap.id != INVALID_TRUTH_ID) {
        auto old_it = truth_to_entity.find(snap.id);
        if (old_it != truth_to_entity.end()) {
            entity_to_truth.erase(old_it->second);
        }
        truth_to_entity[snap.id] = entity;
        entity_to_truth[entity]  = snap.id;
    }

    if (auto layer = resolve_scripting(scripting)) {
        for (const auto& desc : layer->get_components()) {
            if (!desc.name || !desc.has_component || !desc.remove_component) {
                continue;
            }
            if (StringView(desc.name) == "TransformLocal") {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity)) && !has_snapshot_component(snap.components, desc.name)) {
                desc.remove_component(world, SceneNode(entity));
            }
        }
    }

    for (const auto& comp : snap.components) {
        auto desc = find_descriptor(comp.type_name, scripting);
        restore_component(world, SceneNode(entity), comp, desc);
    }

    mark_transform_dirty(world, entity);

    if (snap.parent != INVALID_TRUTH_ID) {
        if (deferred_attachments) {
            deferred_attachments->push_back(PendingAttachment{
                .entity        = entity,
                .parent_id     = snap.parent,
                .sibling_index = snap.sibling_index,
            });
        } else {
            Entity parent = entity_of(snap.parent);
            if (parent != entt::null && world.registry.valid(parent)) {
                insert_child_at(world, parent, entity, snap.sibling_index);
            }
        }
    }

    return entity;
}

void EditorTruth::destroy_entity_by_id(World& world, TruthID id)
{
    Entity entity = entity_of(id);
    if (entity == entt::null) {
        return;
    }

    truth_to_entity.erase(id);
    entity_to_truth.erase(entity);

    if (!world.registry.valid(entity)) {
        return;
    }

    unlink_from_parent(world, entity);
    world.registry.destroy(entity);
}

void EditorTruth::apply_entity_snapshot(World& world, const EntitySnapshot& snap, const ScriptLayer* scripting, Vector<PendingAttachment>* deferred_attachments)
{
    Entity entity = entity_of(snap.id);
    if (entity == entt::null || !world.registry.valid(entity)) {
        return;
    }

    world.set_name(SceneNode(entity), snap.name);

    TruthID current_parent_id = INVALID_TRUTH_ID;
    usize   current_sibling   = 0;
    if (auto parent = world.registry.try_get<Parent>(entity)) {
        if (parent->node.entity != entt::null && world.registry.valid(parent->node.entity)) {
            current_parent_id = id_of(parent->node.entity);
            current_sibling   = find_sibling_index(world, parent->node.entity, entity);
        }
    }

    if (current_parent_id != snap.parent || (snap.parent != INVALID_TRUTH_ID && current_sibling != snap.sibling_index)) {
        unlink_from_parent(world, entity);
        if (snap.parent != INVALID_TRUTH_ID) {
            Entity new_parent = entity_of(snap.parent);
            if (new_parent != entt::null && world.registry.valid(new_parent)) {
                // Apply immediately when target parent already exists so sequential multi-entity
                // reparent/reorder ops invert step-by-step in exact reverse order (R1).
                insert_child_at(world, new_parent, entity, snap.sibling_index);
            } else if (deferred_attachments) {
                bool replaced = false;
                for (auto& existing : *deferred_attachments) {
                    if (existing.entity == entity) {
                        existing.parent_id     = snap.parent;
                        existing.sibling_index = snap.sibling_index;
                        replaced               = true;
                        break;
                    }
                }
                if (!replaced) {
                    deferred_attachments->push_back(PendingAttachment{
                        .entity        = entity,
                        .parent_id     = snap.parent,
                        .sibling_index = snap.sibling_index,
                    });
                }
            }
        }
    }

    if (auto layer = resolve_scripting(scripting)) {
        for (const auto& desc : layer->get_components()) {
            if (!desc.name || !desc.has_component || !desc.remove_component) {
                continue;
            }
            if (StringView(desc.name) == "TransformLocal") {
                continue;
            }
            if (desc.has_component(world, SceneNode(entity)) && !has_snapshot_component(snap.components, desc.name)) {
                desc.remove_component(world, SceneNode(entity));
            }
        }
    }

    for (const auto& comp : snap.components) {
        auto desc = find_descriptor(comp.type_name, scripting);
        restore_component(world, SceneNode(entity), comp, desc);
    }

    mark_transform_dirty(world, entity);
}

void EditorTruth::apply_pending_attachments(World& world, Vector<PendingAttachment>& pending)
{
    if (pending.empty()) {
        return;
    }

    for (const auto& att : pending) {
        if (att.entity == entt::null || !world.registry.valid(att.entity)) {
            continue;
        }
        Entity parent = entity_of(att.parent_id);
        if (parent != entt::null && world.registry.valid(parent)) {
            insert_child_at(world, parent, att.entity, att.sibling_index);
        }
    }
}
