#include <Lyra/Scene.hpp>
#include <Lyra/Utilities/Collections.h>

#include "SelectionModel.h"

using namespace lyra;

bool SelectionModel::is_selected(StringView item) const
{
    return std::find(items.begin(), items.end(), item) != items.end();
}

void SelectionModel::toggle(StringView item)
{
    auto it = std::find(items.begin(), items.end(), item);
    if (it != items.end()) {
        items.erase(it);
    } else {
        items.emplace_back(item);
    }
}

void SelectionModel::select_only(StringView item)
{
    items.clear();
    items.emplace_back(item);
}

void SelectionModel::clear()
{
    items.clear();
}

// -----------------------------------------------------------------------------
// EntitySelection
// -----------------------------------------------------------------------------

bool EntitySelection::empty() const
{
    return entities.empty() && node.entity == entt::null;
}

usize EntitySelection::count() const
{
    if (!entities.empty()) {
        return entities.size();
    }
    return (node.entity != entt::null) ? 1 : 0;
}

bool EntitySelection::contains(Entity entity) const
{
    if (entity == entt::null) {
        return false;
    }
    if (!entities.empty()) {
        return std::find(entities.begin(), entities.end(), entity) != entities.end();
    }
    return node.entity == entity;
}

void EntitySelection::clear()
{
    node = SceneNode{};
    entities.clear();
    anchor              = entt::null;
    last_synced_primary = entt::null;
}

void EntitySelection::select_only(Entity entity)
{
    entities.clear();
    if (entity != entt::null) {
        entities.push_back(entity);
        node   = SceneNode(entity);
        anchor = entity;
    } else {
        node   = SceneNode{};
        anchor = entt::null;
    }
    last_synced_primary = node.entity;
}

void EntitySelection::select_many(View<Entity> list)
{
    entities.clear();
    entities.reserve(list.size());
    HashSet<Entity> seen;
    seen.reserve(list.size());
    for (Entity e : list) {
        if (e != entt::null && seen.insert(e).second) {
            entities.push_back(e);
        }
    }
    if (entities.empty()) {
        node   = SceneNode{};
        anchor = entt::null;
    } else {
        node   = SceneNode(entities.back());
        anchor = entities.front();
    }
    last_synced_primary = node.entity;
}

void EntitySelection::add(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    if (std::find(entities.begin(), entities.end(), entity) == entities.end()) {
        entities.push_back(entity);
    }
    node = SceneNode(entity);
    if (anchor == entt::null) {
        anchor = entity;
    }
    last_synced_primary = node.entity;
}

void EntitySelection::remove(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    entities.erase(std::remove(entities.begin(), entities.end(), entity), entities.end());
    if (entities.empty()) {
        node   = SceneNode{};
        anchor = entt::null;
    } else if (node.entity == entity) {
        node = SceneNode(entities.back());
    }
    if (anchor == entity) {
        anchor = entities.empty() ? entt::null : entities.back();
    }
    last_synced_primary = node.entity;
}

void EntitySelection::toggle(Entity entity)
{
    if (entity == entt::null) {
        return;
    }
    if (contains(entity)) {
        remove(entity);
    } else {
        add(entity);
    }
}

void EntitySelection::select_range(View<Entity> visible_order, Entity target)
{
    if (target == entt::null) {
        return;
    }
    if (anchor == entt::null || visible_order.empty()) {
        select_only(target);
        return;
    }

    auto it_a = std::find(visible_order.begin(), visible_order.end(), anchor);
    auto it_b = std::find(visible_order.begin(), visible_order.end(), target);
    if (it_a == visible_order.end() || it_b == visible_order.end()) {
        select_only(target);
        return;
    }

    if (it_a > it_b) {
        std::swap(it_a, it_b);
    }

    Entity saved_anchor = anchor;
    entities.clear();
    for (auto it = it_a; it <= it_b; ++it) {
        if (*it != entt::null) {
            entities.push_back(*it);
        }
    }
    node                = SceneNode(target);
    anchor              = saved_anchor;
    last_synced_primary = node.entity;
}

void EntitySelection::sync_with_world(const World& world)
{
    // support callers that assign selection.node directly
    if (node.entity != last_synced_primary) {
        if (node.entity == entt::null) {
            clear();
            return;
        }
        select_only(node.entity);
    }

    // prune destroyed entities
    entities.erase(
        std::remove_if(entities.begin(), entities.end(), [&](Entity e) {
            return e == entt::null || !world.registry.valid(e);
        }),
        entities.end());

    if (node.entity != entt::null && !world.registry.valid(node.entity)) {
        node = entities.empty() ? SceneNode{} : SceneNode(entities.back());
    }
    if (entities.empty() && node.entity != entt::null) {
        entities.push_back(node.entity);
    }
    if (anchor != entt::null && !world.registry.valid(anchor)) {
        anchor = entities.empty() ? entt::null : entities.front();
    }
    last_synced_primary = node.entity;
}
