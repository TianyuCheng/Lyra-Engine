target_sources(lyra-unit-tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/test_gpu_retire_queue.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_rhi_objects.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_gpu_dispatch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_rhi_diagnostics.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_binding_arrays.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/test_resource_table.cpp)
