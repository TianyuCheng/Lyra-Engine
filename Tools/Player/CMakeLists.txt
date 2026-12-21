# Player executable
lyra_toolkit(player)
find_package(cxxopts REQUIRED)
target_sources(lyra-player PRIVATE
  Main.cpp
  Renderer.h
  Renderer.cpp
)
target_link_libraries(lyra-player PRIVATE lyra::engine)

if(APPLE)
  set_target_properties(lyra-player PROPERTIES
    INSTALL_RPATH "@executable_path;@executable_path/lib;@executable_path/../lib"
  )
elseif(UNIX)
  set_target_properties(lyra-player PROPERTIES
    INSTALL_RPATH "$ORIGIN;$ORIGIN/lib;$ORIGIN/../lib"
  )
endif()

install(
  TARGETS lyra-player
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
