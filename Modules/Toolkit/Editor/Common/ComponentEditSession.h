#pragma once

#ifndef LYRA_EDITOR_COMMON_COMPONENT_EDIT_SESSION_H
#define LYRA_EDITOR_COMMON_COMPONENT_EDIT_SESSION_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Scripting/ScriptTypes.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

#include "Common/EditorTruth.h"

namespace lyra
{
    struct World;

    /**
     * @brief Manages continuous single-object and multi-object component edit sessions,
     *        mixed-value detection, and undo transaction coalescing independently of InspectorView (D2).
     */
    struct ComponentEditSession
    {
    public:
        struct PendingSingle
        {
            bool   active = false;
            Entity entity = entt::null;
            String component_name;
        };

        struct PendingMulti
        {
            bool                      active = false;
            String                    label;
            String                    component_name;
            Vector<Entity>            targets;
            Vector<ComponentSnapshot> before_components;
        };

        bool is_active() const { return single.active || multi.active; }
        bool is_tracking_single(Entity entity, StringView comp_name) const;
        bool is_tracking_multi(View<Entity> targets, StringView comp_name) const;

        void begin_single(
            AppContext&   context,
            World&        world,
            Entity        entity,
            StringView    comp_name,
            ComponentData before_comp,
            String        label,
            bool          keep_open);

        void begin_multi(
            AppContext&                context,
            World&                     world,
            View<Entity>               targets,
            const ComponentDescriptor& comp,
            ComponentData              pre_primary,
            String                     label,
            bool                       keep_open);

        void begin_transforms(AppContext& context, World& world, View<Entity> targets, String label);
        void flush(AppContext& context, World& world);

        static auto compute_mixed_fields(
            const World&               world,
            const ComponentDescriptor& comp,
            View<Entity>               targets) -> Vector<bool>;

        auto get_pending_single() const -> const PendingSingle& { return single; }
        auto get_pending_multi() const -> const PendingMulti& { return multi; }

    private:
        PendingSingle single;
        PendingMulti  multi;
    };
} // namespace lyra

#endif // LYRA_EDITOR_COMMON_COMPONENT_EDIT_SESSION_H
