#pragma once

#ifndef LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
#define LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scene/SceneTree.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct World;

    struct HierarchyView
    {
    public:
        struct Expansion
        {
            bool expanded = false;
        };

        struct Selection
        {
            SceneNode      node;                  ///< primary (active/last-selected) node
            Vector<Entity> entities = {};         ///< all selected entities (includes node.entity when valid)
            Entity         anchor   = entt::null; ///< range anchor for Shift+Click selection

            // queries
            bool  empty() const;
            usize count() const;
            bool  contains(Entity entity) const;

            // mutations
            void clear();
            void select_only(Entity entity);
            void select_many(View<Entity> list);
            void add(Entity entity);
            void remove(Entity entity);
            void toggle(Entity entity);
            void select_range(View<Entity> visible_order, Entity target);
            void sync_with_world(const World& world);

        private:
            Entity last_synced_primary = entt::null;
        };

        Selection current_selection;

        explicit HierarchyView();

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // outliner navigation & expansion controls
        void expand_all();
        void collapse_all();
        void reveal_entity(Entity entity);
        bool has_pending_reveal() const { return pending_reveal_entity != entt::null; }

        // filter utilities
        static bool subtree_matches_filter(const World& world, const SceneTree& hierarchy, SceneTree::NodeIndex node_idx, StringView filter);

    private:
        enum struct ExpandRequest : uint
        {
            NONE,
            EXPAND_ALL,
            COLLAPSE_ALL,
        };

        SceneTree::NodeIndex selected_node             = SceneTree::INVALID_NODE;
        char                 search_filter[256]        = "";
        Entity               entity_to_delete_children = entt::null;
        ExpandRequest        expand_request            = ExpandRequest::NONE;
        Entity               pending_reveal_entity     = entt::null;
        Vector<Entity>       visible_order             = {};
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
