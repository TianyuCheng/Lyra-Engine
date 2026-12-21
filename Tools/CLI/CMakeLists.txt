# Unified CLI dispatcher (`lyra edit | play | cook | pack`)
add_executable(lyra Main.cpp)

set_target_properties(lyra PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY ${LIBRARY_BIN_DIRECTORY}/
  PREFIX ""
  FOLDER "Toolkit"
)

target_compile_definitions(lyra PRIVATE
  LYRA_VERSION_STRING="${PROJECT_VERSION}"
)

if(APPLE)
  set_target_properties(lyra PROPERTIES
    INSTALL_RPATH "@executable_path;@executable_path/../lib"
  )
elseif(UNIX)
  set_target_properties(lyra PROPERTIES
    INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib"
  )
endif()

install(
  TARGETS lyra
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
