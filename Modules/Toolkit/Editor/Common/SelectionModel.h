#pragma once

#ifndef LYRA_EDITOR_COMMON_SELECTION_MODEL_H
#define LYRA_EDITOR_COMMON_SELECTION_MODEL_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Manages multi-selection logic for strings (e.g. file names, node names).
     */
    struct SelectionModel
    {
    public:
        Vector<String> items; ///< List of currently selected item names.

        /**
         * @brief Check if an item is currently selected.
         */
        bool is_selected(StringView item) const;

        /**
         * @brief Toggle the selection state of an item (Ctrl/Cmd click behavior).
         */
        void toggle(StringView item);

        /**
         * @brief Clear existing selection and select only the specified item.
         */
        void select_only(StringView item);

        /**
         * @brief Clear all selected items.
         */
        void clear();

        /**
         * @brief Check if the selection is empty.
         */
        bool empty() const { return items.empty(); }

        /**
         * @brief Get the number of selected items.
         */
        usize size() const { return items.size(); }
    };

    struct World;
    struct EntitySelection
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

} // namespace lyra

#endif // LYRA_LYRA_EDITOR_SELECTION_MODEL_H
