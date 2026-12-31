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
    struct RenderWorld;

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
        ~HierarchyView();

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
        void  set_search_filter(StringView filter);
        auto  get_search_filter() const -> StringView { return search_filter; }
        usize get_last_search_visit_count() const { return search_cache.last_visit_count; }
        usize get_total_search_visit_count() const { return search_cache.total_visit_count; }
        bool  entity_matches_filter(const World& world, Entity entity, StringView filter, const ScriptLayer* scripting = nullptr) const;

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

        struct SearchCache
        {
            String                        query_text;
            ulong                         tree_revision        = 0;
            ulong                         composition_revision = 0;
            ulong                         state_revision       = 0;
            HashSet<SceneTree::NodeIndex> visible_nodes;
            usize                         last_visit_count  = 0;
            usize                         total_visit_count = 0;
        };

        void  reconcile_subtree_visibility(World& world, Entity root, bool root_detached = false);
        void  reconcile_subtree_visibility_recursive(World& world, Entity entity, bool ancestor_hidden);
        void  prune_invalid_states(const World& world);
        void  bind_world_observers(World& world);
        void  unbind_world_observers();
        void  on_hierarchy_parent_changed(Registry& registry, Entity entity);
        void  on_hierarchy_parent_destroyed(Registry& registry, Entity entity);
        void  on_entity_destroyed(Registry& registry, Entity entity);
        void  on_node_name_changed(Registry& registry, Entity entity);
        usize tracked_descriptors = 0;
        void  refresh_search_cache(World& world, const SceneTree& hierarchy, StringView filter_text, const ScriptLayer* scripting);

        SceneTree::NodeIndex     selected_node             = SceneTree::INVALID_NODE;
        char                     search_filter[256]        = "";
        Entity                   entity_to_delete_children = entt::null;
        ExpandRequest            expand_request            = ExpandRequest::NONE;
        Entity                   pending_reveal_entity     = entt::null;
        Vector<Entity>           visible_order             = {};
        HashSet<Entity>          hidden_entities           = {};
        HashSet<Entity>          locked_entities           = {};
        RenderWorld*             bound_render_world        = nullptr;
        World*                   bound_world               = nullptr;
        std::weak_ptr<ubyte>     bound_world_token         = {};
        Vector<entt::connection> world_connections         = {};
        ulong                    filter_state_revision     = 1;
        SearchCache              search_cache              = {};
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
