target_sources(lyra-unit-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/test_resource_retire.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_renderer_plugins.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_renderer_config.cpp
    ${CMAKE_SOURCE_DIR}/Modules/Rendering/PathTracer/PathTracerSettings.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_shading_model_mesh_pass.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_gpudriven_culling.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_froxel.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_shadow_map_pass.cpp)
