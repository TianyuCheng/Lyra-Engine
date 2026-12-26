lyra_module(player SHARED)
target_sources(lyra-player PRIVATE
  PlayerPlugin.cpp
  Renderer.h
  Renderer.cpp
)
target_link_libraries(lyra-player PRIVATE cxxopts::cxxopts)
