lyra_header(private)

target_sources(lyra-private INTERFACE
  FILE_SET HEADERS
  BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
  FILES
    # asset management system
    Assets/AMSRegistry.h
    Assets/AMSWatcher.h
    Assets/AMSServerImpl.h

    # rendering
    Rendering/RenderWorldImpl.h
    Rendering/SystemTexturesImpl.h
    Rendering/GeometryBufferPoolImpl.h
    Rendering/GeometryCacheImpl.h

    # scene
    Scene/SceneManagerImpl.h
)

target_include_directories(lyra-private INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
