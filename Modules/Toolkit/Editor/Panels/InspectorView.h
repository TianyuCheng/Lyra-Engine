#pragma once

#ifndef LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
#define LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H

// local imports
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    struct InspectorView
    {
    public:
        explicit InspectorView();

        void bind(Application& app);

        void update(AppContext& context);

    private:
        struct PendingEdit
        {
            bool   active = false;
            Entity entity = entt::null;
            String component_name;
        };

        void draw_inspector(AppContext& context, World& world, SceneNode node);
        void flush_pending_edit(AppContext& context, World& world);

        PendingEdit pending_edit;
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
