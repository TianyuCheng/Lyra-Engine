# setup gpu-driven renderer plugin
lyra_module(gpudriven SHARED)

# plugin sources
target_sources(lyra-gpudriven PRIVATE
  GPUDrivenTypes.h
  GPUDrivenSettings.h
  GPUDrivenResources.h
  GPUDrivenResources.cpp
  GPUDrivenRenderer.h
  GPUDrivenRenderer.cpp
  GPUDrivenPlugin.cpp
)
