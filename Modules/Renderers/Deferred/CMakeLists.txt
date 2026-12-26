cmake_policy(SET CMP0079 NEW)

# setup deferred renderer builtin module
lyra_module(deferred OBJECT)

# plugin sources
target_sources(lyra-deferred PRIVATE
  DeferredPlugin.cpp
)

set_target_properties(lyra-deferred PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-deferred PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-deferred lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::deferred)
