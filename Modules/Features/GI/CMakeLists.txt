cmake_policy(SET CMP0079 NEW)

lyra_module(gi-features OBJECT)

target_sources(lyra-gi-features PRIVATE
  DDGIFeature.cpp
  SSGIFeature.cpp
  SurfelGIFeature.cpp
  VoxelGIFeature.cpp
)

set_target_properties(lyra-gi-features PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-gi-features PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-gi-features lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::gi-features)
