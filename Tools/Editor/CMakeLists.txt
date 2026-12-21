cmrc_add_resource_library(
  editor-resources
  NAMESPACE editor
  Icons/file.png
  Icons/folder.png
)
set_target_properties(editor-resources PROPERTIES FOLDER "Resources")

# Core editor library (reusable by lyra-editor and unit tests)
add_library(lyra-editor-core STATIC
  Renderer.h
  Renderer.cpp

  Common/Colors.h
  Common/EditorCommands.h
  Common/EditorCommands.cpp
  Common/EditorLayout.h
  Common/EditorLayout.cpp
  Common/EditorMenuBar.h
  Common/EditorMenuBar.cpp
  Common/SelectionModel.h
  Common/SelectionModel.cpp
  Common/ViewportCanvas.h
  Common/ViewportCanvas.cpp

  Panels/AssetBrowserView.h
  Panels/AssetBrowserView.cpp
  Panels/ConsoleView.h
  Panels/ConsoleView.cpp
  Panels/HierarchyView.h
  Panels/HierarchyView.cpp
  Panels/InspectorView.h
  Panels/InspectorView.cpp
  Panels/SceneView.h
  Panels/SceneView.cpp
)
add_library(lyra::editor-core ALIAS lyra-editor-core)

set_target_properties(lyra-editor-core PROPERTIES
  ARCHIVE_OUTPUT_DIRECTORY ${LIBRARY_BIN_DIRECTORY}/
  FOLDER "Tools"
)
target_include_directories(lyra-editor-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(lyra-editor-core PUBLIC
  lyra::engine
  editor-resources
)

# Editor executable
lyra_toolkit(editor)
find_package(cxxopts REQUIRED)
target_sources(lyra-editor PRIVATE Main.cpp)
target_link_libraries(lyra-editor PRIVATE
  lyra::editor-core
  lyra::camera-control
)

if(APPLE)
  set_target_properties(lyra-editor PROPERTIES
    INSTALL_RPATH "@executable_path;@executable_path/../lib"
  )
elseif(UNIX)
  set_target_properties(lyra-editor PROPERTIES
    INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib"
  )
endif()

install(
  TARGETS lyra-editor
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
