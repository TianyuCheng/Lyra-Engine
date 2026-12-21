# Executed last so all engine libraries, plugins, headers, and tools are
# already installed before assembling the macOS Framework bundle.
if(APPLE AND LYRA_BUILD_FRAMEWORK)
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/InstallMacOSFramework.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/InstallMacOSFramework.cmake"
    @ONLY
  )
  install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/InstallMacOSFramework.cmake")
endif()
