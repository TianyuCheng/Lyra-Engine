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
