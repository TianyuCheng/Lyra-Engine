# setup plugin
lyra_module(miniaudio OBJECT)

find_path(MINIAUDIO_INCLUDE_DIRS "miniaudio.h" REQUIRED)

# plugin sources
target_sources(lyra-miniaudio PRIVATE
  MiniaudioPlugin.cpp
)

target_include_directories(lyra-miniaudio PRIVATE ${MINIAUDIO_INCLUDE_DIRS})
