# Cooker executable (offline asset import/cooking & release packing)
lyra_toolkit(cooker)
find_package(cxxopts REQUIRED)
target_sources(lyra-cooker PRIVATE Main.cpp)
target_link_libraries(lyra-cooker PRIVATE lyra::engine)

if(APPLE)
  set_target_properties(lyra-cooker PROPERTIES
    INSTALL_RPATH "@executable_path;@executable_path/../lib"
  )
elseif(UNIX)
  set_target_properties(lyra-cooker PROPERTIES
    INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib"
  )
endif()

install(
  TARGETS lyra-cooker
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
