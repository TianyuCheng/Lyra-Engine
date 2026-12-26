cmake_policy(SET CMP0079 NEW)

lyra_module(scene-features OBJECT)

target_sources(lyra-scene-features PRIVATE
  GaussianSplatFeature.cpp
  EditorGridFeature.cpp
)

set_target_properties(lyra-scene-features PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-scene-features PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-scene-features lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::scene-features)
