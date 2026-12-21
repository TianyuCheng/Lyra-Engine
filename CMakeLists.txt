cmake_minimum_required(VERSION 3.5..3.27)

# project name and version
project(Lyra-Engine VERSION 0.1 LANGUAGES C CXX)

# cmake config and modules
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/Tools/Configs")
list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/Tools/Vendors")

# settings
include(System)
include(Project)
include(Compiler)

# cmrc
include(CMakeRC)

# project components
add_subdirectory(Tools)
add_subdirectory(Engine)
add_subdirectory(Modules)
add_subdirectory(Tools/Editor)
add_subdirectory(Tools/Player)
add_subdirectory(Tools/Cooker)
add_subdirectory(Tools/CLI)
add_subdirectory(Tests)

# -----------------------------------------------------------------------------
# SDK installation & package export
# -----------------------------------------------------------------------------
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(LYRA_CMAKE_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/Lyra-Engine")
set(LYRA_ASSETS_INSTALL_DIR "${CMAKE_INSTALL_DATAROOTDIR}/Lyra-Engine/Assets")

# Install engine runtime assets (shaders, shading models, etc.)
if(EXISTS "${PROJECT_SOURCE_DIR}/Engine/Assets")
  install(
    DIRECTORY "${PROJECT_SOURCE_DIR}/Engine/Assets/"
    DESTINATION "${LYRA_ASSETS_INSTALL_DIR}"
  )
endif()

# Install runtime third-party shared libraries (e.g. slang, gfx) alongside plugins
set(_LYRA_BIN_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}")
if(WIN32)
  set(_LYRA_BIN_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}")
endif()

if(CMAKE_CONFIGURATION_TYPES)
  set(_LYRA_RUNTIME_SRC_DIR "${LIBRARY_BIN_DIRECTORY}/$<CONFIG>/")
else()
  set(_LYRA_RUNTIME_SRC_DIR "${LIBRARY_BIN_DIRECTORY}/")
endif()

install(
  DIRECTORY "${_LYRA_RUNTIME_SRC_DIR}"
  DESTINATION "${_LYRA_BIN_INSTALL_DIR}"
  FILES_MATCHING
    PATTERN "libslang*.so*"
    PATTERN "libslang*.dylib"
    PATTERN "libgfx*.so*"
    PATTERN "libgfx*.dylib"
    PATTERN "slang*.dll"
    PATTERN "gfx*.dll"
)

# Also install versioned slang/gfx shared libs from vcpkg (e.g. libgfx.0.2026.19.dylib)
set(_LYRA_VCPKG_LIB_DIR "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib")
if(EXISTS "${_LYRA_VCPKG_LIB_DIR}")
  install(
    DIRECTORY "${_LYRA_VCPKG_LIB_DIR}/"
    DESTINATION "${_LYRA_BIN_INSTALL_DIR}"
    FILES_MATCHING
      PATTERN "libgfx.*.dylib"
      PATTERN "libgfx.so.*"
      PATTERN "libslang*.dylib"
      PATTERN "libslang*.so.*"
      PATTERN "*.dwarf" EXCLUDE
      PATTERN "pkgconfig" EXCLUDE
      PATTERN "cmake" EXCLUDE
  )
endif()

# Install public third-party headers referenced by Engine/Include/Lyra/*
# so installed SDK consumers are self-contained without needing vcpkg.
set(_LYRA_THIRDPARTY_INC_DEST "${CMAKE_INSTALL_INCLUDEDIR}/third_party")
set(_LYRA_VCPKG_INC_DIR "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
if(EXISTS "${_LYRA_VCPKG_INC_DIR}")
  foreach(_HDR_DIR absl cpptrace ctrace entt etl fmt glm libassert magic_enum nlohmann spdlog tl toml++)
    if(EXISTS "${_LYRA_VCPKG_INC_DIR}/${_HDR_DIR}")
      install(
        DIRECTORY "${_LYRA_VCPKG_INC_DIR}/${_HDR_DIR}"
        DESTINATION "${_LYRA_THIRDPARTY_INC_DEST}"
      )
    endif()
  endforeach()
endif()

# Export CMake targets
install(
  EXPORT Lyra-EngineTargets
  FILE Lyra-EngineTargets.cmake
  NAMESPACE lyra::
  DESTINATION "${LYRA_CMAKE_INSTALL_DIR}"
)

# Configure and install package config + version files + bindgen helper
configure_package_config_file(
  "${PROJECT_SOURCE_DIR}/Tools/Packages/LyraEngineConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/Lyra-EngineConfig.cmake"
  INSTALL_DESTINATION "${LYRA_CMAKE_INSTALL_DIR}"
  PATH_VARS
    CMAKE_INSTALL_INCLUDEDIR
    CMAKE_INSTALL_LIBDIR
    CMAKE_INSTALL_BINDIR
    LYRA_ASSETS_INSTALL_DIR
)

write_basic_package_version_file(
  "${CMAKE_CURRENT_BINARY_DIR}/Lyra-EngineConfigVersion.cmake"
  VERSION "${PROJECT_VERSION}"
  COMPATIBILITY SameMajorVersion
)

install(
  FILES
    "${CMAKE_CURRENT_BINARY_DIR}/Lyra-EngineConfig.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/Lyra-EngineConfigVersion.cmake"
    "${PROJECT_SOURCE_DIR}/Tools/Packages/LyraBindGen.cmake"
  DESTINATION "${LYRA_CMAKE_INSTALL_DIR}"
)

# Register the installed SDK in the CMake User Package Registry so external
# projects can simply call find_package(Lyra-Engine REQUIRED) with no flags.
install(CODE "
  if(NOT DEFINED ENV{DESTDIR} OR \"\$ENV{DESTDIR}\" STREQUAL \"\")
    if(WIN32 AND DEFINED ENV{APPDATA})
      set(_lyra_reg_dir \"\$ENV{APPDATA}/CMake/Packages/Lyra-Engine\")
    elseif(DEFINED ENV{HOME})
      set(_lyra_reg_dir \"\$ENV{HOME}/.cmake/packages/Lyra-Engine\")
    endif()
    if(_lyra_reg_dir)
      file(MAKE_DIRECTORY \"\${_lyra_reg_dir}\")
      string(MD5 _lyra_reg_id \"\${CMAKE_INSTALL_PREFIX}\")
      file(WRITE \"\${_lyra_reg_dir}/\${_lyra_reg_id}\" \"\${CMAKE_INSTALL_PREFIX}/${LYRA_CMAKE_INSTALL_DIR}\\n\")
      message(STATUS \"Registered Lyra-Engine SDK in CMake package registry: \${CMAKE_INSTALL_PREFIX}/${LYRA_CMAKE_INSTALL_DIR}\")
    endif()
  endif()
")

# On macOS, also assemble a versioned Lyra.framework bundle under <prefix>/Frameworks/
# Added as a trailing subdirectory so install(SCRIPT ...) runs AFTER all targets/headers/plugins.
if(APPLE)
  option(LYRA_BUILD_FRAMEWORK "Assemble Lyra.framework bundle on macOS install" ON)
  if(LYRA_BUILD_FRAMEWORK)
    add_subdirectory(Tools/Packages)
  endif()
endif()
