# find all external dependencies first
find_package(etl REQUIRED)
find_package(glm REQUIRED)
find_package(fmt REQUIRED)
find_package(nfd REQUIRED)
find_package(absl REQUIRED)
find_package(apus REQUIRED)
find_package(entt REQUIRED)
find_package(efsw REQUIRED)
find_package(json REQUIRED)
find_package(toml REQUIRED)
find_package(boxer REQUIRED)
find_package(spdlog REQUIRED)
find_package(libassert REQUIRED)
find_package(magic_enum REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(mikktspace CONFIG REQUIRED)
find_package(tl-expected CONFIG REQUIRED)
find_package(imguizmo REQUIRED)
find_package(nodeeditor REQUIRED)

# create a dependency interface library
add_library(lyra-commons INTERFACE)
add_library(lyra::commons ALIAS lyra-commons)
target_link_libraries(lyra-commons INTERFACE
  # utility libraries
  $<BUILD_INTERFACE:etl::etl>
  $<BUILD_INTERFACE:absl::base>
  $<BUILD_INTERFACE:absl::hash>
  $<BUILD_INTERFACE:absl::meta>
  $<BUILD_INTERFACE:absl::time>
  $<BUILD_INTERFACE:absl::memory>
  $<BUILD_INTERFACE:absl::utility>
  $<BUILD_INTERFACE:absl::strings>
  $<BUILD_INTERFACE:absl::cleanup>
  $<BUILD_INTERFACE:absl::debugging>
  $<BUILD_INTERFACE:absl::algorithm>
  $<BUILD_INTERFACE:absl::flat_hash_map>
  $<BUILD_INTERFACE:absl::flat_hash_set>
  $<BUILD_INTERFACE:absl::btree>
  $<BUILD_INTERFACE:absl::synchronization>
  $<BUILD_INTERFACE:apus::apus>

  # math libraries
  $<BUILD_INTERFACE:glm::glm>

  # ecs libraries
  $<BUILD_INTERFACE:EnTT::EnTT>

  # gui libraries
  $<BUILD_INTERFACE:imgui::imgui>
  $<BUILD_INTERFACE:imguizmo::imguizmo>
  $<BUILD_INTERFACE:nodeeditor::nodeeditor>

  # debugging libraries
  $<BUILD_INTERFACE:fmt::fmt>
  $<BUILD_INTERFACE:spdlog::spdlog>
  $<BUILD_INTERFACE:libassert::assert>

  # config format libraries
  $<BUILD_INTERFACE:json::json>
  $<BUILD_INTERFACE:toml::toml>

  # misc libraries
  $<BUILD_INTERFACE:nfd::nfd>
  $<BUILD_INTERFACE:efsw::efsw>
  $<BUILD_INTERFACE:magic_enum::magic_enum>
  $<BUILD_INTERFACE:tl::expected>
  $<BUILD_INTERFACE:meshoptimizer::meshoptimizer>
  $<BUILD_INTERFACE:mikktspace::mikktspace>

  # common
  $<BUILD_INTERFACE:boxer::boxer>
)

set_target_properties(lyra-commons PROPERTIES EXPORT_NAME commons)
install(
  TARGETS lyra-commons
  EXPORT Lyra-EngineTargets
)

# Install FetchContent public headers referenced by Engine/Include/Lyra/*
set(_LYRA_THIRDPARTY_INC_DEST "${CMAKE_INSTALL_INCLUDEDIR}/third_party")
if(DEFINED apus_SOURCE_DIR AND EXISTS "${apus_SOURCE_DIR}/include/apus")
  install(
    DIRECTORY "${apus_SOURCE_DIR}/include/apus"
    DESTINATION "${_LYRA_THIRDPARTY_INC_DEST}"
  )
endif()
set(_IMGUI_SRC_DIR "${CMAKE_BINARY_DIR}/_deps/imgui-src")
if(EXISTS "${_IMGUI_SRC_DIR}/imgui.h")
  install(
    FILES
      "${_IMGUI_SRC_DIR}/imgui.h"
      "${_IMGUI_SRC_DIR}/imconfig.h"
      "${_IMGUI_SRC_DIR}/imgui_internal.h"
      "${_IMGUI_SRC_DIR}/imstb_rectpack.h"
      "${_IMGUI_SRC_DIR}/imstb_textedit.h"
      "${_IMGUI_SRC_DIR}/imstb_truetype.h"
    DESTINATION "${_LYRA_THIRDPARTY_INC_DEST}"
  )
endif()

# lyra-engine
lyra_shared(engine)

target_sources(lyra-engine PRIVATE
  # assets
  Assets/AMSServer.cpp
  Assets/AMSServerImpl.cpp
  Assets/AMSRegistry.cpp
  Assets/AMSWatcher.cpp
  Assets/AMSUtils.cpp
  Assets/AMSPreview.cpp

  # utilities
  Utilities/Logger.cpp
  Utilities/Msgbox.cpp
  Utilities/Plugin.cpp
  Utilities/STBImpl.cpp
  Utilities/AppPaths.cpp

  # filesystem
  FileSystem/VFSPath.cpp
  FileSystem/VFSTypes.cpp

  # geometry
  Geometry/MeshProcessor.cpp

  # format
  Assets/Format/MeshAsset.cpp
  Assets/Format/GaussianSplatAsset.cpp
  Assets/Format/TextureAsset.cpp
  Assets/Format/JsonAsset.cpp
  Assets/Format/TomlAsset.cpp
  Assets/Format/TextAsset.cpp
  Assets/Format/MaterialAsset.cpp
  Assets/Format/MaterialShaderAsset.cpp
  Assets/Format/ModelAsset.cpp
  Assets/Format/SkeletonAsset.cpp
  Assets/Format/AnimationClipAsset.cpp
  Assets/Format/SceneAsset.cpp
  Assets/Format/PipelineAsset.cpp
  Assets/Format/ShaderAsset.cpp

  # compiler
  Compiler/SLCTypes.cpp
  Compiler/ShaderCache.cpp

  # graphics
  Graphics/RHIHeadlessOverlay.cpp
  Graphics/RHIDiagnosticOverlay.cpp
  Graphics/RHIDiagnostics.cpp
  Graphics/RHIInits.cpp
  Graphics/RHITypes.cpp
  Graphics/RHIUtils.cpp

  # physics
  Physics/PhysicsTypes.cpp

  # audio
  Audio/AudioTypes.cpp

  # rendering
  Rendering/FrameArena.cpp
  Rendering/FrameGraph.cpp
  Rendering/FrameGraphAllocator.cpp
  Rendering/FrameGraphBuilder.cpp
  Rendering/FrameGraphTexture.cpp
  Rendering/GeometryBufferPool.cpp
  Rendering/GeometryBufferPoolImpl.cpp
  Rendering/GeometryCache.cpp
  Rendering/GeometryCacheImpl.cpp
  Rendering/GPUTimeline.cpp
  Rendering/ResourceRetire.cpp
  Rendering/FrameScheduler.cpp
  Rendering/RendererManager.cpp
  Rendering/RendererSettings.cpp
  Rendering/RenderFeature.cpp
  Rendering/Pipeline.cpp
  Rendering/SystemTextures.cpp
  Rendering/SystemSamplers.cpp
  Rendering/ProceduralMesh.cpp
  Rendering/RenderWorld.cpp
  Rendering/RenderWorldImpl.cpp
  Rendering/ShadingModelRegistry.cpp
  Rendering/MaterialShaderCompiler.cpp
  Rendering/MaterialTextureTable.cpp
  Rendering/MeshPass.cpp
  Rendering/Passes/ClearPass.cpp
  Rendering/Passes/DepthPrepass.cpp
  Rendering/Passes/EditorGridPass.cpp
  Rendering/Passes/GBufferPass.cpp
  Rendering/Passes/BloomPass.cpp
  Rendering/Passes/AutoExposurePass.cpp
  Rendering/Passes/DepthOfFieldPass.cpp
  Rendering/Passes/FXAAPass.cpp
  Rendering/Passes/MotionVectorPass.cpp
  Rendering/Passes/TAAPass.cpp
  Rendering/Passes/TonemappingPass.cpp
  Rendering/Passes/VignettePass.cpp
  Rendering/Passes/SkyPass.cpp
  Rendering/Passes/LightCullingPass.cpp
  Rendering/Passes/HiZPyramidPass.cpp
  Rendering/Passes/SkinningPass.cpp
  Rendering/Passes/GPUSortPass.cpp
  Rendering/Passes/ShadowMapPass.cpp
  Rendering/Passes/ForwardPass.cpp
  Rendering/Passes/OceanPass.cpp
  Rendering/Passes/CloudPass.cpp
  Rendering/Passes/FogPass.cpp
  Rendering/Passes/VoxelGIPass.cpp
  Rendering/Passes/SurfelGIPass.cpp
  Rendering/Passes/DDGIPass.cpp
  Rendering/Passes/SSGIPass.cpp
  Rendering/Passes/GaussianSplatPass.cpp

  # windowing
  Windowing/WSIState.cpp
  Windowing/WSITypes.cpp

  # uisystem
  UISystem/Renderer/GUITypes.cpp
  UISystem/Widgets/UI.cpp
  UISystem/Widgets/UITree.cpp
  UISystem/Widgets/UIDock.cpp
  UISystem/Widgets/UIGizmo.cpp
  UISystem/Widgets/UILayout.cpp
  UISystem/Widgets/UIDialog.cpp
  UISystem/Widgets/UICommand.cpp
  UISystem/Widgets/UIControls.cpp
  UISystem/Widgets/UIProperty.cpp
  UISystem/Widgets/UIInternals.cpp
  UISystem/Widgets/UINodeEditor.cpp

  # scene
  Scene/SceneTree.cpp
  Scene/SceneManager.cpp
  Scene/SceneManagerImpl.cpp
  Scene/AnimationSystem.cpp

  # jobs
  JobSystem/JobScheduler.cpp
  JobSystem/Dispatch.cpp

  # input
  InputSystem/InputManager.cpp

  # runtime
  Runtime/Application.cpp
  Runtime/AssetLayer.cpp
  Runtime/Project.cpp
  Runtime/SceneLayer.cpp
  Runtime/RenderLayer.cpp
  Runtime/TimingLayer.cpp
  Runtime/UILayer.cpp
  Runtime/InputLayer.cpp
  Runtime/ScriptLayer.cpp

  # scripting
  Scripting/ScriptCommandQueue.cpp
  Scripting/ScriptContext.cpp
  Scripting/ScriptQuery.cpp
  Scripting/ScriptRegistry.cpp
)

# reflection for core components
lyra_bindgen(engine
  MODULE Components
  HEADERS
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Mesh.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Light.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Sun.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Camera.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Physics.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Audio.h
    ${CMAKE_SOURCE_DIR}/Engine/Include/Lyra/Components/Transform.h
)

# link headers and common
target_link_libraries(lyra-engine PRIVATE lyra::private)
target_link_libraries(lyra-engine PUBLIC lyra::commons)
target_link_libraries(lyra-engine PUBLIC lyra::headers)
add_dependencies(lyra-engine lyra-headers-gen)

# Precompiled Headers (PCH)
if(LYRA_ENABLE_PCH)
  target_precompile_headers(lyra-engine PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:<Lyra/Lyra.hpp>>"
  )
endif()

# link builtin plugins
target_link_libraries(lyra-engine PRIVATE lyra::mockgpu)
target_link_libraries(lyra-engine PRIVATE lyra::mockwindow)
target_link_libraries(lyra-engine PRIVATE lyra::mockphysics)
target_link_libraries(lyra-engine PRIVATE lyra::mockaudio)
target_link_libraries(lyra-engine PRIVATE lyra::miniaudio)
target_link_libraries(lyra-engine PRIVATE lyra::jolt)
target_link_libraries(lyra-engine PRIVATE lyra::mesh)
target_link_libraries(lyra-engine PRIVATE lyra::model)
target_link_libraries(lyra-engine PRIVATE lyra::scene)
target_link_libraries(lyra-engine PRIVATE lyra::imgui)
target_link_libraries(lyra-engine PRIVATE lyra::gsplat)
target_link_libraries(lyra-engine PRIVATE lyra::loader)
target_link_libraries(lyra-engine PRIVATE lyra::packer)
target_link_libraries(lyra-engine PRIVATE lyra::preview)
target_link_libraries(lyra-engine PRIVATE lyra::texture)
target_link_libraries(lyra-engine PRIVATE lyra::material)
target_link_libraries(lyra-engine PRIVATE lyra::shader)
