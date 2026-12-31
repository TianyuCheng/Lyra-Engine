#pragma once

#ifndef LYRA_TOOLKIT_EDITOR_APP_H
#define LYRA_TOOLKIT_EDITOR_APP_H

#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

#include "Renderer.h"
#include "Panels/SceneView.h"
#include "Common/EditorTruth.h"
#include "Panels/ConsoleView.h"
#include "Common/EditorLayout.h"
#include "Panels/HierarchyView.h"
#include "Panels/InspectorView.h"
#include "Panels/AssetBrowserView.h"

namespace lyra
{
    struct EditorApp
    {
    public:
        UILayer          ui_layer;
        EditorTruth      truth;
        EditorLayout     layout{EditorLayoutDescriptor{.layout = {.bottom = 0.35f}}};
        ConsoleView      console{4096};
        AssetBrowserView files;
        InspectorView    inspector;
        HierarchyView    hierarchy;
        SceneView        scene;
        EditorRenderer   renderer;
        Vector<String>   commands;

        EditorApp(const GUIDescriptor& desc, Project& project);
        ~EditorApp();

        void bind(Application& app);
        void update(AppContext& context);
        void render(AppContext& context);
    };

} // namespace lyra

#endif // LYRA_TOOLKIT_EDITOR_APP_H
