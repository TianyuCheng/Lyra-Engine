# LyraBindGen.cmake
# Provides lyra_bindgen() and lyra_reflect() helpers for both in-tree builds
# and external projects consuming an installed Lyra-Engine SDK.

function(lyra_bindgen NAME)
  cmake_parse_arguments(BINDGEN "" "MODULE;OUTPUT" "HEADERS;SOURCES" ${ARGN})

  # Support both bare target names (external projects: "my-demo")
  # and in-tree targets prefixed with "lyra-" (e.g. "engine" -> "lyra-engine").
  if(TARGET "${NAME}")
    set(TARGET_NAME "${NAME}")
  elseif(TARGET "lyra-${NAME}")
    set(TARGET_NAME "lyra-${NAME}")
  else()
    message(FATAL_ERROR "lyra_bindgen: target '${NAME}' (or 'lyra-${NAME}') does not exist.")
  endif()

  if(NOT BINDGEN_MODULE)
    set(BINDGEN_MODULE "${TARGET_NAME}")
  endif()

  if(NOT BINDGEN_OUTPUT)
    set(BINDGEN_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/${BINDGEN_MODULE}.gen.cpp")
  endif()

  set(ABSOLUTE_INPUTS "")
  foreach(HEADER ${BINDGEN_HEADERS})
    if(NOT IS_ABSOLUTE "${HEADER}")
      set(HEADER_ABS "${CMAKE_CURRENT_SOURCE_DIR}/${HEADER}")
    else()
      set(HEADER_ABS "${HEADER}")
    endif()
    list(APPEND ABSOLUTE_INPUTS "${HEADER_ABS}")
  endforeach()

  foreach(SOURCE ${BINDGEN_SOURCES})
    if(NOT IS_ABSOLUTE "${SOURCE}")
      set(SOURCE_ABS "${CMAKE_CURRENT_SOURCE_DIR}/${SOURCE}")
    else()
      set(SOURCE_ABS "${SOURCE}")
    endif()
    list(APPEND ABSOLUTE_INPUTS "${SOURCE_ABS}")
  endforeach()

  get_filename_component(OUT_DIR "${BINDGEN_OUTPUT}" DIRECTORY)

  # Resolve the bindgen executable target (in-tree vs installed SDK).
  if(TARGET lyra-bindgen)
    set(LYRA_BINDGEN_TOOL lyra-bindgen)
  elseif(TARGET lyra::bindgen)
    set(LYRA_BINDGEN_TOOL lyra::bindgen)
  else()
    find_program(LYRA_BINDGEN_TOOL NAMES lyra-bindgen REQUIRED)
  endif()

  add_custom_command(
    OUTPUT "${BINDGEN_OUTPUT}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${OUT_DIR}"
    COMMAND ${LYRA_BINDGEN_TOOL} -m "${BINDGEN_MODULE}" -o "${BINDGEN_OUTPUT}" ${ABSOLUTE_INPUTS}
    DEPENDS ${LYRA_BINDGEN_TOOL} ${ABSOLUTE_INPUTS}
    COMMENT "Running lyra-bindgen for ${TARGET_NAME} -> ${BINDGEN_OUTPUT}"
    VERBATIM
  )

  target_sources(${TARGET_NAME} PRIVATE "${BINDGEN_OUTPUT}")
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Include")
    target_include_directories(${TARGET_NAME} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/Include>")
  else()
    target_include_directories(${TARGET_NAME} PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>")
  endif()
  target_include_directories(${TARGET_NAME} PRIVATE "${OUT_DIR}")
  target_include_directories(${TARGET_NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

  # track headers/sources in IDE projects
  target_sources(${TARGET_NAME} PRIVATE ${BINDGEN_HEADERS} ${BINDGEN_SOURCES})
endfunction()

function(lyra_reflect TARGET_NAME)
  lyra_bindgen(${TARGET_NAME} ${ARGN})
endfunction()

# Define a standalone Lyra project shared library with standard C++20,
# engine linkage, cross-platform RPATHs, and optional lyra-bindgen reflection.
function(lyra_project NAME)
  cmake_parse_arguments(PROJ "NO_BINDGEN" "MODULE;OUTPUT" "HEADERS;SOURCES" ${ARGN})

  add_library(${NAME} SHARED)
  target_compile_features(${NAME} PUBLIC cxx_std_20)
  target_link_libraries(${NAME} PRIVATE lyra::engine)

  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/Source")
    target_include_directories(${NAME} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Source")
  endif()

  set_target_properties(${NAME} PROPERTIES
    PREFIX ""
    BUILD_RPATH "${LYRA_LIB_DIR}"
    INSTALL_RPATH "$<IF:$<PLATFORM_ID:Darwin>,@loader_path,$ORIGIN>;${LYRA_LIB_DIR}"
  )

  if(NOT PROJ_NO_BINDGEN AND (PROJ_HEADERS OR PROJ_SOURCES))
    set(_bindgen_args "")
    if(PROJ_MODULE)
      list(APPEND _bindgen_args MODULE "${PROJ_MODULE}")
    endif()
    if(PROJ_OUTPUT)
      list(APPEND _bindgen_args OUTPUT "${PROJ_OUTPUT}")
    endif()
    if(PROJ_HEADERS)
      list(APPEND _bindgen_args HEADERS ${PROJ_HEADERS})
    endif()
    if(PROJ_SOURCES)
      list(APPEND _bindgen_args SOURCES ${PROJ_SOURCES})
    endif()
    lyra_bindgen(${NAME} ${_bindgen_args})
  elseif(PROJ_HEADERS OR PROJ_SOURCES)
    target_sources(${NAME} PRIVATE ${PROJ_HEADERS} ${PROJ_SOURCES})
  endif()
endfunction()
