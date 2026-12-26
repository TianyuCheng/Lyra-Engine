lyra_header(private)

target_sources(lyra-private INTERFACE
  FILE_SET HEADERS
  BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
  FILES
    # asset management system
    Lyra/Assets/AMSRegistry.h
    Lyra/Assets/AMSWatcher.h
    Lyra/Assets/AMSServerImpl.h

    # compiler
    Lyra/Compiler/HostShaderFormat.h
    Lyra/Compiler/MetalShaderFormat.h

    # graphics
    Lyra/Graphics/RHIHeadlessOverlay.h
    Lyra/Graphics/RHIDiagnosticOverlay.h

    # job system
    Lyra/JobSystem/JobClosurePool.h
    Lyra/JobSystem/JobSystemInternal.h

    # rendering
    Lyra/Rendering/RenderFeatureGraph.h
    Lyra/Rendering/RenderWorldImpl.h
    Lyra/Rendering/GeometryBufferPoolImpl.h
    Lyra/Rendering/GeometryCacheImpl.h

    # scene
    Lyra/Scene/SceneManagerImpl.h

    # ui system
    Lyra/UISystem/ImGui.h
    Lyra/UISystem/Widgets/UIInternals.h
)

target_include_directories(lyra-private INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
