#pragma once

#ifndef LYRA_ENGINE_SCENE_WORLD_H
#define LYRA_ENGINE_SCENE_WORLD_H

#include <Lyra/Utilities/ECS.h>
#include <Lyra/Utilities/Pointer.h>

// local imports
#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Components/Transform.h>

namespace lyra
{

    /**
     * @brief The World struct manages the ECS registry and scene graph operations.
     */
    struct World
    {
        // underlying ECS registry.
        Registry registry;

        // Registry-owned callbacks remain valid if panels are destroyed or rebound.
        struct CompositionRevision
        {
            ulong       value = 0;
            static void changed(Registry& reg, Entity)
            {
                ++reg.ctx().get<CompositionRevision>().value;
            }
        };

        template <class... T>
        void track_composition()
        {
            registry.ctx().emplace<CompositionRevision>();
            (registry.on_construct<T>().template connect<&CompositionRevision::changed>(), ...);
            (registry.on_destroy<T>().template connect<&CompositionRevision::changed>(), ...);
        }

        // lifetime token for safe observer invalidation when World is destroyed
        Ref<ubyte> lifetime_token = std::make_shared<ubyte>(1);

        /**
         * @brief Access the underlying registry.
         * @return Reference to the registry.
         */
        FORCE_INLINE auto& operator->() { return registry; }

        /**
         * @brief Access the underlying registry (const).
         * @return Const reference to the registry.
         */
        FORCE_INLINE const auto& operator->() const { return registry; }

        /**
         * @brief Create a view of entities having the specified components.
         * @tparam T Types of components to include in the view.
         * @return An EnTT view.
         */
        template <typename... T>
        FORCE_INLINE auto view() { return registry.view<T...>(); }

        /**
         * @brief Create a read-only view of entities having the specified components.
         * @tparam T Types of components to include in the view.
         * @return An EnTT view (const — never creates component pools).
         */
        template <typename... T>
        FORCE_INLINE auto view() const { return registry.view<T...>(); }

        /**
         * @brief Create a view for a specific node.
         * @tparam T Types of components.
         * @param node The scene node.
         * @return An EnTT view.
         */
        template <typename... T>
        FORCE_INLINE auto view(const SceneNode node) { return registry.view<T...>(node.entity); }

        /**
         * @brief Create a read-only view for a specific node.
         * @tparam T Types of components.
         * @param node The scene node.
         * @return An EnTT view (const — never creates component pools).
         */
        template <typename... T>
        FORCE_INLINE auto view(const SceneNode node) const { return registry.view<T...>(node.entity); }

        /**
         * @brief Check if a node has any of the specified components.
         * @tparam T Types of components.
         * @param node The scene node.
         * @return True if the node has any of the components, false otherwise.
         */
        template <typename... T>
        FORCE_INLINE bool any_of(const SceneNode node) const
        {
            return registry.any_of<T...>(node.entity);
        }

        /**
         * @brief Check if a node has all of the specified components.
         * @tparam T Types of components.
         * @param node The scene node.
         * @return True if the node has all of the components, false otherwise.
         */
        template <typename... T>
        FORCE_INLINE bool all_of(const SceneNode node) const
        {
            return registry.all_of<T...>(node.entity);
        }

        /**
         * @brief Add or replace a component on a scene node.
         * @tparam T Type of the component.
         * @tparam Args Argument types for component construction.
         * @param node The scene node.
         * @param args Arguments for component construction.
         */
        template <typename T, typename... Args>
        FORCE_INLINE decltype(auto) add_component(const SceneNode node, Args&&... args)
        {
            return registry.emplace_or_replace<T>(node, std::forward<Args>(args)...);
        }

        template <typename... T>
        FORCE_INLINE decltype(auto) get_component(const SceneNode node)
        {
            return registry.get<T...>(node);
        }

        template <typename... T>
        FORCE_INLINE decltype(auto) get_component(const SceneNode node) const
        {
            return registry.get<T...>(node);
        }

        /**
         * @brief Create a new entity with default TransformLocal and TransformWorld components.
         * @return The created Entity.
         */
        FORCE_INLINE Entity create()
        {
            // every entity in the scene must have transforms attached
            auto node = registry.create();
            registry.emplace<TransformLocal>(node);
            registry.emplace<TransformWorld>(node);
            return node;
        }

        FORCE_INLINE Entity create(const String& name)
        {
            // every entity in the scene must have transforms attached
            auto node = create();
            registry.emplace<NodeName>(node, name);
            return node;
        }

        FORCE_INLINE void set_name(const SceneNode node, const String& name)
        {
            registry.emplace_or_replace<NodeName>(node, name);
        }

        /**
         * @brief Insert a child node at a specific sibling index under a parent node.
         * @param node The parent node.
         * @param child The child node to attach/insert.
         * @param index Target zero-based sibling index (clamped to child count).
         */
        FORCE_INLINE void insert_child(const SceneNode node, const SceneNode child, usize index)
        {
            const Parent* existing_parent = registry.try_get<Parent>(child);
            const bool    already_child   = existing_parent && existing_parent->node == node;

            if (existing_parent && !already_child) {
                if (existing_parent->node.entity != entt::null && registry.valid(existing_parent->node.entity) &&
                    registry.any_of<Children>(existing_parent->node)) {
                    registry.get<Children>(existing_parent->node).nodes.remove(child);
                }
            }

            auto& c = registry.get_or_emplace<Children>(node);
            if (!already_child && index >= c.nodes.size()) {
                // O(1) tail append fast path: SceneTree::on_parent_constructed appends in O(1).
                c.nodes.push_back(child);
                registry.emplace_or_replace<Parent>(child, node);
                return;
            }

            if (already_child) {
                c.nodes.remove(child);
            }
            const usize clamped = (index < c.nodes.size()) ? index : c.nodes.size();
            c.nodes.insert(c.nodes.begin() + static_cast<std::ptrdiff_t>(clamped), child);

            if (!already_child) {
                registry.emplace_or_replace<Parent>(child, node);
            }
            // Notify Children observers only when non-tail ordering changed.
            registry.patch<Children>(node, [](Children&) {
            });
        }

        /**
         * @brief Add a child node to the end of a parent node's ordered children in O(1).
         * @param node The parent node.
         * @param child The child node to add.
         */
        FORCE_INLINE void add_child(const SceneNode node, const SceneNode child)
        {
            const Parent* existing_parent = registry.try_get<Parent>(child);
            if (existing_parent) {
                if (existing_parent->node == node) {
                    return;
                }
                if (existing_parent->node.entity != entt::null && registry.valid(existing_parent->node.entity) &&
                    registry.any_of<Children>(existing_parent->node)) {
                    registry.get<Children>(existing_parent->node).nodes.remove(child);
                }
            }

            registry.get_or_emplace<Children>(node).nodes.push_back(child);
            registry.emplace_or_replace<Parent>(child, node);
        }

        /**
         * @brief Remove a child node from its parent.
         * @param node The parent node.
         * @param child The child node to remove.
         */
        FORCE_INLINE void del_child(const SceneNode node, const SceneNode child)
        {
            // delete parent component first so SceneTree detaches before Children updates
            registry.remove<Parent>(child);

            // remove child entry without triggering redundant O(k) full-parent sync
            if (node.entity != entt::null && registry.valid(node.entity) && registry.any_of<Children>(node)) {
                registry.get<Children>(node).nodes.remove(child);
            }
        }

        /**
         * @brief Reorder an existing child within its parent's ordered children list.
         * @param node The parent node.
         * @param child The child node to move.
         * @param target_index Zero-based destination slot index after removal (clamped).
         * @return True if the sibling order changed.
         */
        FORCE_INLINE bool reorder_child(const SceneNode node, const SceneNode child, usize target_index)
        {
            if (node.entity == entt::null || !registry.valid(node.entity) || !registry.any_of<Children>(node)) {
                return false;
            }

            auto& nodes     = registry.get<Children>(node).nodes;
            usize old_index = nodes.size();
            for (usize i = 0; i < nodes.size(); ++i) {
                if (nodes[i] == child) {
                    old_index = i;
                    break;
                }
            }
            if (old_index >= nodes.size()) {
                return false;
            }

            const usize max_slot = (nodes.size() > 0) ? (nodes.size() - 1) : 0;
            const usize clamped  = (target_index < max_slot) ? target_index : max_slot;
            if (clamped == old_index) {
                return false;
            }

            registry.patch<Children>(node, [&](Children& c) {
                c.nodes.remove(child);
                const usize pos = (clamped < c.nodes.size()) ? clamped : c.nodes.size();
                c.nodes.insert(c.nodes.begin() + static_cast<std::ptrdiff_t>(pos), child);
            });
            return true;
        }

        /**
         * @brief Set the parent of a node.
         * @param node The node.
         * @param parent The parent node to set.
         */
        FORCE_INLINE void set_parent(const SceneNode node, const SceneNode parent)
        {
            add_child(parent, node);
        }

        /**
         * @brief Change the parent of a node, removing it from its old parent if it exists.
         * @param node The node to reparent.
         * @param parent The new parent node.
         */
        FORCE_INLINE void reparent(const SceneNode node, const SceneNode parent)
        {
            // delete from old parent
            if (auto old_parent = registry.try_get<Parent>(node)) {
                del_child(old_parent->node, node);
            }

            // connect new parent node
            add_child(parent, node);
        }

        /**
         * @brief Change the parent of a node and place it at a specific sibling index.
         * @param node The node to reparent.
         * @param parent The new parent node.
         * @param index Target zero-based sibling index under the new parent.
         */
        FORCE_INLINE void reparent_at(const SceneNode node, const SceneNode parent, usize index)
        {
            if (auto old_parent = registry.try_get<Parent>(node)) {
                del_child(old_parent->node, node);
            }

            insert_child(parent, node, index);
        }

        /**
         * @brief Multiply the local scale of a node.
         * @param node The scene node.
         * @param scale The scale factor.
         */
        FORCE_INLINE void scale(const SceneNode node, const Vector3& scale)
        {
            if (!registry.all_of<TransformLocal>(node)) {
                registry.emplace<TransformLocal>(node);
            }
            registry.patch<TransformLocal>(node, [&](TransformLocal& transform) {
                transform.scale *= scale;
                transform.flags |= TransformFlag::LOCAL_DIRTY;
            });
        }

        /**
         * @brief Translate the local position of a node.
         * @param node The scene node.
         * @param translation The translation vector.
         */
        FORCE_INLINE void translate(const SceneNode node, const Vector3& translation)
        {
            if (!registry.all_of<TransformLocal>(node)) {
                registry.emplace<TransformLocal>(node);
            }
            registry.patch<TransformLocal>(node, [&](TransformLocal& transform) {
                transform.position += translation;
                transform.flags |= TransformFlag::LOCAL_DIRTY;
            });
        }

        /**
         * @brief Rotate the local rotation of a node by a quaternion.
         * @param node The scene node.
         * @param rotation The rotation quaternion.
         */
        FORCE_INLINE void rotate(const SceneNode node, const Quaternion& rotation)
        {
            if (!registry.all_of<TransformLocal>(node)) {
                registry.emplace<TransformLocal>(node);
            }
            registry.patch<TransformLocal>(node, [&](TransformLocal& transform) {
                transform.rotation *= rotation;
                transform.flags |= TransformFlag::LOCAL_DIRTY;
            });
        }

        /**
         * @brief Rotate the local rotation of a node using axis-angle.
         * @param node The scene node.
         * @param axis The rotation axis.
         * @param angle The rotation angle in degrees.
         */
        FORCE_INLINE void rotate(const SceneNode node, const Vector3& axis, float angle)
        {
            rotate(node, glm::angleAxis(glm::radians(angle), axis));
        }

        /**
         * @brief recursively destroy a node and all of its descendants, keeping surviving parent Children clean.
         * @param node The root scene node to destroy.
         */
        FORCE_INLINE void destroy_tree(const SceneNode node)
        {
            if (!registry.valid(node.entity)) return;

            // Unlink the destroyed root from its surviving parent so Children::nodes never retains stale handles (R3).
            if (auto parent = registry.try_get<Parent>(node.entity)) {
                SceneNode parent_node = parent->node;
                del_child(parent_node, node);
            }

            destroy_tree_descendants(node);
        }

    private:
        FORCE_INLINE void destroy_tree_descendants(const SceneNode node)
        {
            if (!registry.valid(node.entity)) return;

            if (auto children = registry.try_get<Children>(node.entity)) {
                auto nodes = children->nodes;
                for (auto child : nodes) {
                    destroy_tree_descendants(child);
                }
            }

            registry.destroy(node.entity);
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_SCENE_WORLD_H
