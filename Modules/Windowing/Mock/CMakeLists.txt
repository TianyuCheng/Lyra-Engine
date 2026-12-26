# setup plugin
lyra_module(mockwindow OBJECT)

# plugin sources
target_sources(lyra-mockwindow PRIVATE
  MockWindowPlugin.cpp
)
