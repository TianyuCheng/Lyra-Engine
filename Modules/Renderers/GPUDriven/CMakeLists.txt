cmake_policy(SET CMP0079 NEW)

# setup gpu-driven renderer builtin module
lyra_module(gpudriven OBJECT)

# plugin sources
target_sources(lyra-gpudriven PRIVATE
  GPUDrivenPlugin.cpp
)

set_target_properties(lyra-gpudriven PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(lyra-gpudriven PRIVATE LYRA_BUILD_SHARED)
add_dependencies(lyra-gpudriven lyra-headers-gen)

target_link_libraries(lyra-engine PRIVATE lyra::gpudriven)
