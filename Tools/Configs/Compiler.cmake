# Suppress developer warnings
set(CMAKE_SUPPRESS_DEVELOPER_WARNINGS 1 CACHE BOOL "Suppress developer warnings")

# export compilation database
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# use position independent code for shared libraries
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# enable C++ 20
set(CMAKE_CXX_STANDARD 20)

# For Visual Studio
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

# For Visual Studio (export .lib for .dll)
set(CMAKE_WINDOWS_EXPORT_ALL_SYMBOLS ON)

# Default symbol visibility for shared libraries (GCC/Clang)
set(CMAKE_CXX_VISIBILITY_PRESET default)
set(CMAKE_VISIBILITY_INLINES_HIDDEN OFF)

# Enable ccache/sccache if available and no launcher was explicitly configured
if(NOT CMAKE_CXX_COMPILER_LAUNCHER)
  find_program(LYRA_CCACHE_PROGRAM NAMES ccache sccache)
  if(LYRA_CCACHE_PROGRAM)
    set(CMAKE_CXX_COMPILER_LAUNCHER "${LYRA_CCACHE_PROGRAM}")
    set(CMAKE_C_COMPILER_LAUNCHER "${LYRA_CCACHE_PROGRAM}")
  endif()
endif()

# Precompiled Headers Option (defaults to OFF to optimize incremental rebuilds)
option(LYRA_ENABLE_PCH "Enable precompiled headers for accelerated compilation" OFF)

if(MSVC)
  # ignore the stupid warning from MSVC
  add_compile_options("/wd4996")
  add_compile_options("/wd5030") # unrecognized attribute (e.g. [[lyra::...]])

  # enable automatic multi-thread compilation (MSBuild/VS only; Ninja parallelizes natively and /MP disables ccache)
  if(CMAKE_GENERATOR MATCHES "Visual Studio")
    add_compile_options("/MP")
  endif()

  # ensure utf-8 encoding
  add_compile_options("/utf-8")
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  # disable unknown custom attribute warning for LLVM/Clang
  add_compile_options("-Wno-unknown-attributes")
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  # disable unknown custom attribute warning for GCC
  add_compile_options("-Wno-attributes")
endif()

if(APPLE)
  # suppress benign duplicate static library warnings from transitive plugin dependencies
  add_link_options("-Wl,-no_warn_duplicate_libraries")
endif()
