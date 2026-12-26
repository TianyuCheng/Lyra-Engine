cmake_policy(SET CMP0079 NEW)

lyra_module(core-features OBJECT)

target_sources(lyra-core-features PRIVATE
  ForwardFeature.cpp
  DeferredFeature.cpp
)

set_target_properties(lyra-core-features PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-core-features PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-core-features lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::core-features)
