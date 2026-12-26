# setup plugin
lyra_module(imgui OBJECT)

# plugin sources
target_sources(lyra-imgui PRIVATE
  ImGuiPlugin.cpp
  GUIRenderer.h
  GUIRenderer.cpp
)

# plugin resources
cmrc_add_resource_library(
  imgui-resources
  NAMESPACE imgui
  Fonts/Texts.ttf
  Fonts/Icons.ttf
  Shaders/GUIShader.slang
)

find_package(imgui REQUIRED)
target_link_libraries(lyra-imgui PRIVATE imgui::headers)
target_link_libraries(lyra-imgui PRIVATE imgui-resources)

# move resources under folder
set_target_properties(imgui-resources PROPERTIES FOLDER "Resources")
