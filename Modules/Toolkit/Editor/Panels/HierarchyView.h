#pragma once

#ifndef LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
#define LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scene/SceneTree.h>

// local imports
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    struct HierarchyView
    {
    public:
        struct Expansion
        {
            bool expanded = false;
        };

        struct Selection
        {
            SceneNode node;
        };

        Selection current_selection;

        explicit HierarchyView();

        void bind(Application& app);

        void update(AppContext& context);

        static bool subtree_matches_filter(const World& world, const SceneTree& hierarchy, SceneTree::NodeIndex node_idx, StringView filter);

    private:
        SceneTree::NodeIndex selected_node             = SceneTree::INVALID_NODE;
        char                 search_filter[256]        = "";
        Entity               entity_to_delete_children = entt::null;
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_HIERARCHY_VIEW_H
