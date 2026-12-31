#pragma once

#ifndef LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
#define LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Scripting/ScriptTypes.h>

namespace lyra
{
    struct InspectorView
    {
    public:
        explicit InspectorView();

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // component authoring actions (undoable via EditorTruth + marks SceneManager dirty)
        bool add_component(AppContext& context, SceneNode node, StringView type_name);
        bool remove_component(AppContext& context, SceneNode node, StringView type_name);
        bool reset_component(AppContext& context, SceneNode node, StringView type_name);
        bool set_component_disabled(AppContext& context, SceneNode node, StringView type_name, bool disabled);

        // component value clipboard
        bool copy_component(AppContext& context, SceneNode node, StringView type_name);
        bool paste_component(AppContext& context, SceneNode node, StringView type_name);
        bool has_copied_component(StringView type_name) const;

    private:
        struct PendingEdit
        {
            bool   active = false;
            Entity entity = entt::null;
            String component_name;
        };

        struct ComponentClipboard
        {
            String        type_name;
            ComponentData data;
            bool          disabled = false;
        };

        void draw_inspector(AppContext& context, World& world, SceneNode node);
        void draw_add_component_picker(AppContext& context, World& world, ScriptLayer& scripting, SceneNode node);
        void flush_pending_edit(AppContext& context, World& world);

        PendingEdit        pending_edit;
        ComponentClipboard component_clipboard;
        bool               open_add_component_modal = false;
        bool               show_add_component_modal = false;
        char               component_search[128]    = "";
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
