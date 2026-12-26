cmake_policy(SET CMP0079 NEW)

# setup pathtracer renderer builtin module
lyra_module(pathtracer OBJECT)

# plugin sources
target_sources(lyra-pathtracer PRIVATE
  PathTracerPlugin.cpp
)

set_target_properties(lyra-pathtracer PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-pathtracer PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-pathtracer lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::pathtracer)
