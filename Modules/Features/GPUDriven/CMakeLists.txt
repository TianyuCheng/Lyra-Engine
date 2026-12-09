cmake_policy(SET CMP0079 NEW)

lyra_module(gpudriven-feature OBJECT)

target_sources(lyra-gpudriven-feature PRIVATE
  GPUDrivenFeature.cpp
  GPUDrivenResources.cpp
  GPUDrivenRenderer.cpp
)

set_target_properties(lyra-gpudriven-feature PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-gpudriven-feature PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-gpudriven-feature lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::gpudriven-feature)
