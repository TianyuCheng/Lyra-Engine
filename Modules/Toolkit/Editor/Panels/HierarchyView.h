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
    struct ScriptLayer;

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

        // entity visibility & pick-lock controls
        void  set_entity_hidden(World& world, Entity entity, bool hidden);
        bool  is_entity_hidden(const World& world, Entity entity) const;
        bool  is_entity_explicitly_hidden(Entity entity) const;
        void  toggle_entity_hidden(World& world, Entity entity);
        void  unhide_all(World& world);
        usize hidden_count() const { return hidden_entities.size(); }

        void  set_entity_locked(Entity entity, bool locked);
        bool  is_entity_locked(const World& world, Entity entity) const;
        bool  is_entity_explicitly_locked(Entity entity) const;
        void  toggle_entity_locked(Entity entity);
        void  unlock_all();
        usize locked_count() const { return locked_entities.size(); }

        // search & component-type filtering utilities
        bool entity_matches_filter(const World& world, Entity entity, StringView filter, const ScriptLayer* scripting = nullptr) const;

        static bool subtree_matches_filter(
            const World&         world,
            const SceneTree&     hierarchy,
            SceneTree::NodeIndex node_idx,
            StringView           filter,
            const ScriptLayer*   scripting = nullptr);

    private:
        enum struct ExpandRequest : uint
        {
            NONE,
            EXPAND_ALL,
            COLLAPSE_ALL,
        };

        void reconcile_subtree_visibility(World& world, Entity root);
        void prune_invalid_states(const World& world);

        SceneTree::NodeIndex     selected_node             = SceneTree::INVALID_NODE;
        char                     search_filter[256]        = "";
        Entity                   entity_to_delete_children = entt::null;
        ExpandRequest            expand_request            = ExpandRequest::NONE;
        Entity                   pending_reveal_entity     = entt::null;
        Vector<Entity>           visible_order             = {};
        HashSet<Entity>          hidden_entities           = {};
        HashSet<Entity>          locked_entities           = {};
        HashMap<Entity, uint8_t> pre_hide_disabled_masks   = {};
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
