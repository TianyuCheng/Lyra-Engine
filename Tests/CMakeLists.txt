# ==============================================================================
# RHI Tests (Requires GPU device, generates/verifies image output)
# ==============================================================================
lyra_sample(rhi-tests)
find_package(Stb REQUIRED)
find_package(doctest REQUIRED)

target_sources(lyra-rhi-tests PRIVATE
  main.cpp
  ./common/helper.cpp
  ./common/uniform.cpp
  ./common/geometry.cpp
  ./common/render.cpp
  ./common/texture.cpp
  ./common/pipeline.cpp
  ./common/app.cpp
  ./common/context.cpp
)
target_link_libraries(lyra-rhi-tests PRIVATE doctest::doctest)
target_include_directories(lyra-rhi-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/common ${Stb_INCLUDE_DIR})
target_compile_definitions(lyra-rhi-tests PRIVATE LYRA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

find_package(Vulkan)
if(${Vulkan_FOUND})
  target_compile_definitions(lyra-rhi-tests PRIVATE LYRA_VULKAN_SUPPORT)
endif()

# exercise real dynamic loading without keeping either app linked into the test process
lyra_sample(app-tests)
target_sources(lyra-app-tests PRIVATE app_plugins.cpp ../Tools/CLI/AppHost.cpp)
target_link_libraries(lyra-app-tests PRIVATE doctest::doctest)
target_compile_definitions(lyra-app-tests PRIVATE LYRA_APP_DIR="$<TARGET_FILE_DIR:lyra-player>")
add_dependencies(lyra-app-tests lyra-editor lyra-player lyra-slang)

# Target to build all test executables
add_custom_target(lyra-testkit DEPENDS lyra lyra-rhi-tests lyra-unit-tests lyra-app-tests)
set_target_properties(lyra-testkit PROPERTIES FOLDER "Targets")

# ==============================================================================
# Unit Tests (Fast, headless, no GPU required)
# ==============================================================================
lyra_sample(unit-tests)

target_sources(lyra-unit-tests PRIVATE unit_main.cpp)
target_link_libraries(lyra-unit-tests PRIVATE doctest::doctest lyra::editor lyra::private)
target_include_directories(lyra-unit-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/common)
target_compile_definitions(lyra-unit-tests PRIVATE LYRA_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
add_dependencies(lyra-unit-tests lyra-headers-gen)

# Test suites
add_subdirectory(rhi)
add_subdirectory(unit)

# ==============================================================================
# Execution Targets
# ==============================================================================

# run unit tests directly
add_custom_target(
  unit-tests
  COMMAND $<TARGET_FILE:lyra-unit-tests>
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  COMMENT "Run Lyra Unit Tests"
  DEPENDS lyra-unit-tests
  VERBATIM)
set_target_properties(unit-tests PROPERTIES FOLDER "Targets")

# run rhi tests directly
add_custom_target(
  rhi-tests
  COMMAND $<TARGET_FILE:lyra-rhi-tests>
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  COMMENT "Run Lyra RHI Tests"
  DEPENDS lyra-rhi-tests
  VERBATIM)
set_target_properties(rhi-tests PROPERTIES FOLDER "Targets")

# add custom target to run test kit with HTML report
find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(Python3_FOUND)
  message(STATUS "Python interpreter: ${Python3_EXECUTABLE}")
  message(STATUS "Python version: ${Python3_VERSION}")
  add_custom_target(
    testkit
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pack_cli.py $<TARGET_FILE:lyra>
    COMMAND $<TARGET_FILE:lyra-app-tests>
    COMMAND ${Python3_EXECUTABLE} -u ${PROJECT_SOURCE_DIR}/Tools/Scripts/runtest.py $<TARGET_FILE:lyra-rhi-tests> --directory ${CMAKE_CURRENT_BINARY_DIR}
    COMMENT "Run TestKit with HTML report!"
    DEPENDS lyra lyra-rhi-tests lyra-unit-tests lyra-app-tests
    VERBATIM)
  set_target_properties(testkit PROPERTIES FOLDER "Targets")
endif()

enable_testing()
add_test(NAME PackTests COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/pack_cli.py $<TARGET_FILE:lyra>)
add_test(NAME AppTests COMMAND lyra-app-tests)
add_test(NAME UnitTests COMMAND lyra-unit-tests)
add_test(NAME RHITests COMMAND lyra-rhi-tests)
