cmrc_add_resource_library(
  editor-resources
  NAMESPACE editor
  Icons/file.png
  Icons/folder.png
)
set_target_properties(editor-resources PROPERTIES FOLDER "Resources")

lyra_module(editor SHARED)
target_sources(lyra-editor PRIVATE
  EditorApp.h
  EditorApp.cpp
  EditorPlugin.cpp
  Renderer.h
  Renderer.cpp

  Common/AssetDocumentManager.h
  Common/AssetDocumentManager.cpp
  Common/Colors.h
  Common/ComponentEditSession.h
  Common/ComponentEditSession.cpp
  Common/EditorActions.h
  Common/EditorActions.cpp
  Common/EditorAssetSlot.h
  Common/EditorAssetSlot.cpp
  Common/EditorCommands.h
  Common/EditorCommands.cpp
  Common/EditorLayout.h
  Common/EditorLayout.cpp
  Common/EditorMenuBar.h
  Common/EditorMenuBar.cpp
  Common/EditorSession.h
  Common/EditorSession.cpp
  Common/EditorTruth.h
  Common/EditorTruth.cpp
  Common/PlaySession.h
  Common/PlaySession.cpp
  Common/SelectionModel.h
  Common/SelectionModel.cpp
  Common/ViewportCanvas.h
  Common/ViewportCanvas.cpp

  Panels/AssetBrowserView.h
  Panels/AssetBrowserView.cpp
  Panels/ConsoleView.h
  Panels/ConsoleView.cpp
  Panels/EnvironmentView.h
  Panels/EnvironmentView.cpp
  Panels/HierarchyView.h
  Panels/HierarchyView.cpp
  Panels/InspectorView.h
  Panels/InspectorView.cpp
  Panels/SceneView.h
  Panels/SceneView.cpp
)
target_link_libraries(lyra-editor PRIVATE cxxopts::cxxopts editor-resources lyra::camera-control)
target_include_directories(lyra-editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
