#pragma once

#ifndef LYRA_TOOLKIT_EDITOR_APP_H
#define LYRA_TOOLKIT_EDITOR_APP_H

#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

#include "Renderer.h"
#include "Panels/SceneView.h"
#include "Common/EditorTruth.h"
#include "Common/PlaySession.h"
#include "Panels/ConsoleView.h"
#include "Common/EditorLayout.h"
#include "Common/EditorActions.h"
#include "Panels/HierarchyView.h"
#include "Panels/InspectorView.h"
#include "Panels/EnvironmentView.h"
#include "Panels/AssetBrowserView.h"

namespace lyra
{
    struct EditorApp
    {
    public:
        UILayer               ui_layer;
        EditorTruth           truth;
        PlaySession           play_session;
        EditorPanelVisibility panel_visibility;
        EditorRecentScenes    recent_scenes;
        EditorClipboard       clipboard;
        EditorLayout          layout;
        ConsoleView           console{4096};
        AssetBrowserView      files;
        InspectorView         inspector;
        EnvironmentView       environment;
        HierarchyView         hierarchy;
        SceneView             scene;
        EditorRenderer        renderer;
        Vector<String>        commands;

        EditorApp(const GUIDescriptor& desc, Project& project);
        ~EditorApp();

        void bind(Application& app);
        void update(AppContext& context);
        void render(AppContext& context);
        void destroy(AppContext& context);

    private:
        bool on_close_requested();

        AppContext* bound_context = nullptr;
        Window*     bound_window  = nullptr;
    };

} // namespace lyra

#endif // LYRA_TOOLKIT_EDITOR_APP_H
