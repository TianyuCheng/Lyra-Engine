include(FetchContent)

# define lightusd project
FetchContent_Declare(
  lightusd
  GIT_REPOSITORY https://github.com/lighttransport/LightUSD.git
  GIT_TAG        v0.9.1
)

set(TINYUSDZ_CXX_EXCEPTIONS ON CACHE BOOL "" FORCE)
set(TINYUSDZ_NO_WERROR ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(lightusd)

if (TARGET tinyusdz_static)
  set(_lightusd_target tinyusdz_static)
elseif (TARGET tinyusdz)
  set(_lightusd_target tinyusdz)
elseif (TARGET lightusd)
  set(_lightusd_target lightusd)
endif()

if (DEFINED _lightusd_target)
  target_include_directories(${_lightusd_target} SYSTEM INTERFACE ${lightusd_SOURCE_DIR}/src)
  target_compile_options(${_lightusd_target} PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/w>
    $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-w>
  )
  if(NOT TARGET lightusd::lightusd)
    add_library(lightusd::lightusd ALIAS ${_lightusd_target})
  endif()
  set_target_properties(${_lightusd_target} PROPERTIES FOLDER "Vendors")
endif()

# mark lightusd as found
set(lightusd_FOUND TRUE)
set(LightUSD_FOUND TRUE)
