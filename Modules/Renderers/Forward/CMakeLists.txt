cmake_policy(SET CMP0079 NEW)

# setup forward renderer builtin module
lyra_module(forward OBJECT)

# plugin sources
target_sources(lyra-forward PRIVATE
  ForwardRenderer.h
  ForwardRenderer.cpp
  ForwardPlugin.cpp
)

set_target_properties(lyra-forward PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-forward PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-forward lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::forward)
