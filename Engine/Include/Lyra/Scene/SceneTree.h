#pragma once

#ifndef LYRA_ENGINE_SCENE_SCENE_TREE_H
#define LYRA_ENGINE_SCENE_SCENE_TREE_H

#include <Lyra/Scene/World.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief auxiliary tree hierarchy for fast scene traversal and transform updates.
     *
     * this class maintains a tree representation of the scene graph and a cached traversal order.
     * it uses entt signals to stay in sync with the world ecs incrementally.
     */
    struct SceneTree
    {
    public:
        using NodeIndex = uint;

        constexpr static NodeIndex INVALID_NODE = NodeIndex(-1);

        struct Node
        {
            Entity    entity;
            NodeIndex parent       = INVALID_NODE;
            NodeIndex first_child  = INVALID_NODE;
            NodeIndex last_child   = INVALID_NODE;
            NodeIndex next_sibling = INVALID_NODE;
            uint      root_slot    = INVALID_NODE;
            uint      depth        = 0;
        };

        /**
         * @brief RAII scope that defers sibling-order reconciliation until the batch finishes.
         */
        struct BatchGuard
        {
            SceneTree* tree = nullptr;

            explicit BatchGuard(SceneTree& in_tree) : tree(&in_tree)
            {
                tree->begin_batch();
            }
            ~BatchGuard()
            {
                if (tree) {
                    tree->end_batch();
                }
            }

            BatchGuard(const BatchGuard&)            = delete;
            BatchGuard& operator=(const BatchGuard&) = delete;
        };

        explicit SceneTree(World& world);
        virtual ~SceneTree();

        /**
         * @brief Defer sibling-order reconciliation during bulk hierarchy mutations.
         */
        void begin_batch();

        /**
         * @brief Flush deferred sibling-order reconciliations for affected parents once.
         */
        void end_batch();

        /**
         * @brief Monotonically increasing structural revision bumped on hierarchy mutations.
         */
        FORCE_INLINE uint64_t get_revision() const { return revision; }

        /**
         * @brief manually trigger a reconstruction of the hierarchy from the world.
         */
        void rebuild();

        /**
         * @brief update world transforms of all nodes in the hierarchy.
         *
         * recursively propagates transforms from roots to children.
         */
        void update();

        /**
         * @brief helper to find a node index by entity.
         */
        FORCE_INLINE NodeIndex find_node(Entity entity) const
        {
            auto it = entity_to_node.find(entity);
            return (it != entity_to_node.end()) ? it->second : INVALID_NODE;
        }

        /**
         * @brief helpers for iterator begin
         */
        FORCE_INLINE auto begin() { return roots.begin(); }
        FORCE_INLINE auto begin() const { return roots.begin(); }

        /**
         * @brief helpers for iterator end
         */
        FORCE_INLINE auto end() { return roots.end(); }
        FORCE_INLINE auto end() const { return roots.end(); }

        /**
         * @brief helpers to retrieve SceneTree::Node.
         */
        FORCE_INLINE Node& at(NodeIndex i) { return nodes.at(i); }
        FORCE_INLINE auto  at(NodeIndex i) const -> const Node& { return nodes.at(i); }

        /**
         * @brief helper to retrieve total number of nodes in the scene.
         */
        FORCE_INLINE usize size() const { return nodes.size(); }

    private:
        // incremental update helpers
        void on_node_constructed(Registry& registry, Entity entity);
        void on_node_destroyed(Registry& registry, Entity entity);
        void on_parent_constructed(Registry& registry, Entity entity);
        void on_parent_destroyed(Registry& registry, Entity entity);
        void on_children_updated(Registry& registry, Entity entity);

        void attach_to_parent(NodeIndex node_idx, NodeIndex parent_idx);
        void detach_from_parent(NodeIndex node_idx);
        void add_root(NodeIndex node_idx);
        void remove_root(NodeIndex node_idx);
        void sync_children_order(NodeIndex parent_idx);

        void update_node_recursive(NodeIndex node_idx, const Matrix4x4& parent_xform, bool parent_dirty);

        World&                     world;
        Vector<Node>               nodes;
        Vector<NodeIndex>          roots;
        Vector<NodeIndex>          free_nodes;
        HashMap<Entity, NodeIndex> entity_to_node;
        HashSet<NodeIndex>         pending_sync_parents;
        uint                       batch_depth = 0;
        uint64_t                   revision    = 1;
    };

} // namespace lyra

#endif // LYRA_ENGINE_SCENE_SCENE_TREE_H
