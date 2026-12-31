#include <Lyra/Scene/SceneTree.h>

using namespace lyra;

SceneTree::SceneTree(World& world) : world(world)
{
    // bind signals for incremental updates
    world.registry.on_construct<TransformLocal>().connect<&SceneTree::on_node_constructed>(this);
    world.registry.on_destroy<TransformLocal>().connect<&SceneTree::on_node_destroyed>(this);
    world.registry.on_construct<Parent>().connect<&SceneTree::on_parent_constructed>(this);
    world.registry.on_update<Parent>().connect<&SceneTree::on_parent_constructed>(this);
    world.registry.on_destroy<Parent>().connect<&SceneTree::on_parent_destroyed>(this);
    world.registry.on_update<Children>().connect<&SceneTree::on_children_updated>(this);

    // initial rebuild for existing entities
    rebuild();
}

SceneTree::~SceneTree()
{
    // disconnect signals
    world.registry.on_construct<TransformLocal>().disconnect<&SceneTree::on_node_constructed>(this);
    world.registry.on_destroy<TransformLocal>().disconnect<&SceneTree::on_node_destroyed>(this);
    world.registry.on_construct<Parent>().disconnect<&SceneTree::on_parent_constructed>(this);
    world.registry.on_update<Parent>().disconnect<&SceneTree::on_parent_constructed>(this);
    world.registry.on_destroy<Parent>().disconnect<&SceneTree::on_parent_destroyed>(this);
    world.registry.on_update<Children>().disconnect<&SceneTree::on_children_updated>(this);
}

void SceneTree::begin_batch()
{
    ++batch_depth;
}

void SceneTree::end_batch()
{
    if (batch_depth == 0) {
        return;
    }
    --batch_depth;
    if (batch_depth == 0 && !pending_sync_parents.empty()) {
        for (NodeIndex parent_idx : pending_sync_parents) {
            sync_children_order(parent_idx);
        }
        pending_sync_parents.clear();
        ++revision;
    }
}

void SceneTree::add_root(NodeIndex node_idx)
{
    if (node_idx == INVALID_NODE || node_idx >= nodes.size()) return;
    if (nodes[node_idx].root_slot != INVALID_NODE) return;
    nodes[node_idx].root_slot = static_cast<uint>(roots.size());
    roots.push_back(node_idx);
}

void SceneTree::remove_root(NodeIndex node_idx)
{
    if (node_idx == INVALID_NODE || node_idx >= nodes.size()) return;
    uint slot = nodes[node_idx].root_slot;
    if (slot == INVALID_NODE || slot >= roots.size()) return;

    // O(1) swap-and-pop root removal (eliminates O(N^2) bulk load / rebuild scans, M4)
    NodeIndex last = roots.back();
    roots[slot]    = last;
    if (last != INVALID_NODE && last < nodes.size()) {
        nodes[last].root_slot = slot;
    }
    roots.pop_back();
    nodes[node_idx].root_slot = INVALID_NODE;
}

void SceneTree::rebuild()
{
    nodes.clear();
    roots.clear();
    free_nodes.clear();
    entity_to_node.clear();
    pending_sync_parents.clear();

    // Reserve upfront and batch parent attachment so rebuild() runs in strictly O(N) time (M4).
    const auto transform_view = world.registry.view<TransformLocal>();
    nodes.reserve(transform_view.size());
    roots.reserve(transform_view.size());
    entity_to_node.reserve(transform_view.size());

    begin_batch();

    // 1. Construct nodes for all entities with transforms
    for (auto entity : transform_view) {
        on_node_constructed(world.registry, entity);
    }

    // 2. Attach parenting links in O(1) per child without per-child resynchronization
    for (auto entity : world.registry.view<Parent>()) {
        on_parent_constructed(world.registry, entity);
    }

    // 3. Reconcile each parent's linked sibling chain once in O(k) (O(N) total)
    for (auto entity : world.registry.view<Children>()) {
        NodeIndex parent_idx = find_node(entity);
        if (parent_idx != INVALID_NODE) {
            pending_sync_parents.insert(parent_idx);
        }
    }

    end_batch();
    ++revision;
}

void SceneTree::update()
{
    for (NodeIndex root_idx : roots) {
        update_node_recursive(root_idx, Matrix4x4(1.0f), false);
    }
}

void SceneTree::on_node_constructed(Registry& registry, Entity entity)
{
    NodeIndex node_idx;
    if (!free_nodes.empty()) {
        node_idx = free_nodes.back();
        free_nodes.pop_back();
        nodes[node_idx] = {entity, INVALID_NODE, INVALID_NODE, INVALID_NODE, INVALID_NODE, INVALID_NODE, 0};
    } else {
        node_idx = static_cast<NodeIndex>(nodes.size());
        nodes.push_back({entity, INVALID_NODE, INVALID_NODE, INVALID_NODE, INVALID_NODE, INVALID_NODE, 0});
    }

    entity_to_node[entity] = node_idx;
    add_root(node_idx);
    ++revision;
}

void SceneTree::on_node_destroyed(Registry& registry, Entity entity)
{
    NodeIndex node_idx = find_node(entity);
    if (node_idx == INVALID_NODE) return;

    detach_from_parent(node_idx);
    remove_root(node_idx);

    nodes[node_idx] = {};
    entity_to_node.erase(entity);
    free_nodes.push_back(node_idx);
    ++revision;
}

void SceneTree::on_parent_constructed(Registry& registry, Entity entity)
{
    NodeIndex node_idx = find_node(entity);
    if (node_idx == INVALID_NODE) return;

    auto&     parent_comp = registry.get<Parent>(entity);
    NodeIndex parent_idx  = find_node(parent_comp.node.entity);

    if (parent_idx != INVALID_NODE) {
        detach_from_parent(node_idx); // remove from old parent
        attach_to_parent(node_idx, parent_idx);

        if (batch_depth > 0) {
            pending_sync_parents.insert(parent_idx);
        } else {
            // O(1) fast path: ordinary tail appends already match Children::nodes order.
            const Children* children_comp = registry.try_get<Children>(parent_comp.node.entity);
            if (children_comp && children_comp->nodes.size() > 1 && children_comp->nodes.back().entity != entity) {
                sync_children_order(parent_idx);
            }
        }
        ++revision;
    }
}

void SceneTree::on_parent_destroyed(Registry& registry, Entity entity)
{
    NodeIndex node_idx = find_node(entity);
    if (node_idx == INVALID_NODE) return;

    detach_from_parent(node_idx);
    add_root(node_idx);
    ++revision;
}

void SceneTree::on_children_updated(Registry&, Entity entity)
{
    NodeIndex parent_idx = find_node(entity);
    if (parent_idx == INVALID_NODE) return;

    if (batch_depth > 0) {
        pending_sync_parents.insert(parent_idx);
    } else {
        sync_children_order(parent_idx);
    }
    ++revision;
}

void SceneTree::attach_to_parent(NodeIndex node_idx, NodeIndex parent_idx)
{
    auto& node        = nodes[node_idx];
    node.parent       = parent_idx;
    node.next_sibling = INVALID_NODE;

    // O(1) tail append via cached last_child pointer (S1)
    auto& parent_node = nodes[parent_idx];
    if (parent_node.first_child == INVALID_NODE) {
        parent_node.first_child = node_idx;
        parent_node.last_child  = node_idx;
    } else {
        nodes[parent_node.last_child].next_sibling = node_idx;
        parent_node.last_child                     = node_idx;
    }

    // O(1) root removal regardless of entity creation order (M4)
    remove_root(node_idx);
}

void SceneTree::sync_children_order(NodeIndex parent_idx)
{
    if (parent_idx == INVALID_NODE || parent_idx >= nodes.size()) return;

    const Children* children_comp = world.registry.try_get<Children>(nodes[parent_idx].entity);
    if (!children_comp) return;

    // O(k) reconciliation using O(1) hash membership (S1)
    Vector<NodeIndex>  attached;
    HashSet<NodeIndex> attached_set;
    for (NodeIndex c = nodes[parent_idx].first_child; c != INVALID_NODE; c = nodes[c].next_sibling) {
        attached.push_back(c);
        attached_set.insert(c);
    }
    if (attached.size() <= 1) {
        nodes[parent_idx].last_child = nodes[parent_idx].first_child;
        return;
    }

    Vector<NodeIndex>  ordered;
    HashSet<NodeIndex> emitted;
    ordered.reserve(attached.size());
    emitted.reserve(attached.size());

    // emit attached children in authoritative Children::nodes order
    for (const SceneNode& child_node : children_comp->nodes) {
        NodeIndex c_idx = find_node(child_node.entity);
        if (c_idx == INVALID_NODE || !attached_set.contains(c_idx)) {
            continue;
        }
        if (emitted.insert(c_idx).second) {
            ordered.push_back(c_idx);
        }
    }

    // preserve any attached children not listed in Children::nodes at the tail
    for (NodeIndex c_idx : attached) {
        if (emitted.insert(c_idx).second) {
            ordered.push_back(c_idx);
        }
    }

    // relink first_child -> next_sibling chain and cached last_child
    nodes[parent_idx].first_child = ordered.empty() ? INVALID_NODE : ordered.front();
    nodes[parent_idx].last_child  = ordered.empty() ? INVALID_NODE : ordered.back();
    for (usize i = 0; i < ordered.size(); ++i) {
        nodes[ordered[i]].next_sibling = (i + 1 < ordered.size()) ? ordered[i + 1] : INVALID_NODE;
    }
}

void SceneTree::detach_from_parent(NodeIndex node_idx)
{
    auto& node = nodes[node_idx];
    if (node.parent == INVALID_NODE) return;

    auto& parent_node = nodes[node.parent];
    if (parent_node.first_child == node_idx) {
        parent_node.first_child = node.next_sibling;
        if (parent_node.last_child == node_idx) {
            parent_node.last_child = INVALID_NODE;
        }
    } else {
        NodeIndex prev_sibling = parent_node.first_child;
        while (prev_sibling != INVALID_NODE && nodes[prev_sibling].next_sibling != node_idx) {
            prev_sibling = nodes[prev_sibling].next_sibling;
        }
        if (prev_sibling != INVALID_NODE) {
            nodes[prev_sibling].next_sibling = node.next_sibling;
            if (parent_node.last_child == node_idx) {
                parent_node.last_child = prev_sibling;
            }
        }
    }

    node.parent       = INVALID_NODE;
    node.next_sibling = INVALID_NODE;
}

void SceneTree::update_node_recursive(NodeIndex node_idx, const Matrix4x4& parent_xform, bool parent_dirty)
{
    auto& node            = nodes[node_idx];
    auto  entity          = node.entity;
    auto& local_transform = world.get_component<TransformLocal>(entity);

    Matrix4x4 next_world_xform = Matrix4x4(1.0f);
    bool      is_dirty         = parent_dirty || local_transform.flags.contains(TransformFlag::LOCAL_DIRTY);
    if (is_dirty) {
        // mark world dirty for children
        local_transform.flags.set(TransformFlag::WORLD_DIRTY);

        // calculate local transform matrix
        Matrix4x4 scale       = glm::scale(Matrix4x4(1.0f), local_transform.scale);
        Matrix4x4 rotation    = glm::mat4_cast(local_transform.rotation);
        Matrix4x4 translation = glm::translate(Matrix4x4(1.0f), local_transform.position);
        Matrix4x4 local_xform = translation * rotation * scale;

        next_world_xform = parent_xform * local_xform;
        world.registry.patch<TransformWorld>(entity, [&](TransformWorld& world_transform) {
            world_transform.xform = next_world_xform;
        });

        // clear local dirty flag
        local_transform.flags.unset(TransformFlag::LOCAL_DIRTY);
    } else {
        next_world_xform = world.get_component<TransformWorld>(entity).xform;
        // ensure world dirty is cleared if we didn't update
        local_transform.flags.unset(TransformFlag::WORLD_DIRTY);
    }

    // traverse children
    NodeIndex child_idx = node.first_child;
    while (child_idx != INVALID_NODE) {
        update_node_recursive(child_idx, next_world_xform, is_dirty);
        child_idx = nodes[child_idx].next_sibling;
    }
}
