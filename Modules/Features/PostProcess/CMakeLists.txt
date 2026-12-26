cmake_policy(SET CMP0079 NEW)

lyra_module(postprocess-features OBJECT)

target_sources(lyra-postprocess-features PRIVATE
  AutoExposureFeature.cpp
  BloomFeature.cpp
  DepthOfFieldFeature.cpp
  FXAAFeature.cpp
  TAAFeature.cpp
  VignetteFeature.cpp
)

set_target_properties(lyra-postprocess-features PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-postprocess-features PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-postprocess-features lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::postprocess-features)
