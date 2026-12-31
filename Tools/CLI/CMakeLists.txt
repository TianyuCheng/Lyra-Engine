# Unified CLI dispatcher (`lyra edit | play | cook | pack`)
find_package(cxxopts REQUIRED)
add_executable(lyra Main.cpp AppHost.cpp Cooker.cpp)
add_dependencies(lyra lyra-editor lyra-player)
target_link_libraries(lyra PRIVATE lyra::engine cxxopts::cxxopts)

set_target_properties(lyra PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${LIBRARY_BIN_DIRECTORY}/
  BUILD_WITH_INSTALL_RPATH TRUE
  PREFIX ""
  FOLDER "Toolkit"
)

target_compile_definitions(lyra PRIVATE
  LYRA_VERSION_STRING="${PROJECT_VERSION}"
)

if(APPLE)
  set_target_properties(lyra PROPERTIES
    INSTALL_RPATH "@executable_path;@executable_path/lib;@executable_path/../lib;@executable_path/../Frameworks"
  )
elseif(UNIX)
  set_target_properties(lyra PROPERTIES
    INSTALL_RPATH "$ORIGIN;$ORIGIN/lib;$ORIGIN/../lib"
  )
endif()

install(
  TARGETS lyra
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

add_custom_target(
  show-lyra
  COMMAND ${CMAKE_COMMAND} -E echo $<TARGET_FILE_DIR:lyra>
  COMMAND ${CMAKE_COMMAND} -E echo $<TARGET_FILE_NAME:lyra>
  VERBATIM)
set_target_properties(show-lyra PROPERTIES FOLDER "Targets")
