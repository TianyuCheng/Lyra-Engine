cmake_policy(SET CMP0079 NEW)

lyra_module(environment-features OBJECT)

target_sources(lyra-environment-features PRIVATE
  CloudFeature.cpp
  FogFeature.cpp
  OceanFeature.cpp
)

set_target_properties(lyra-environment-features PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-environment-features PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-environment-features lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::environment-features)
