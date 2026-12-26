include(FetchContent)
if(POLICY CMP0169)
  cmake_policy(SET CMP0169 OLD)
endif()

# define minicoro project
FetchContent_Declare(
  minicoro
  GIT_REPOSITORY https://github.com/edubart/minicoro.git
  GIT_TAG        02dad0f8b7cbb12fe6e216ae7a76db15ca55cd7b # v0.2.0
)

# get properties
FetchContent_GetProperties(minicoro)

# populate minicoro
if(NOT minicoro_POPULATED)
  FetchContent_Populate(minicoro)
endif()

# add minicoro header-only interface target
if(NOT TARGET minicoro)
  add_library(minicoro INTERFACE)
  target_include_directories(minicoro INTERFACE
    $<BUILD_INTERFACE:${minicoro_SOURCE_DIR}>
  )
  add_library(minicoro::minicoro ALIAS minicoro)
endif()

# mark minicoro as found
set(minicoro_FOUND TRUE)
