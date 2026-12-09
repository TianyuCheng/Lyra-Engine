cmake_policy(SET CMP0079 NEW)

lyra_module(pathtracer-feature OBJECT)

target_sources(lyra-pathtracer-feature PRIVATE
  PathTracerFeature.cpp
  PathTracerRenderer.cpp
  PathTracerSettings.cpp
)

set_target_properties(lyra-pathtracer-feature PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-pathtracer-feature PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-pathtracer-feature lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::pathtracer-feature)
