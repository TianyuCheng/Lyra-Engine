lyra_header(headers)

target_sources(lyra-headers INTERFACE
  FILE_SET HEADERS
  BASE_DIRS ${CMAKE_CURRENT_SOURCE_DIR}
  FILES
    # detail headers
    Lyra/Utilities/Detail/Arena.h
    Lyra/Utilities/Detail/Blackboard.h
    Lyra/Utilities/Detail/Services.h

    # utilities headers
    Lyra/Utilities/Assert.h
    Lyra/Utilities/Binary.h
    Lyra/Utilities/BitFlags.h
    Lyra/Utilities/Bounds.h
    Lyra/Utilities/Collections.h
    Lyra/Utilities/Compatibility.h
    Lyra/Utilities/Config.h
    Lyra/Utilities/Conversion.h
    Lyra/Utilities/ECS.h
    Lyra/Utilities/Enums.h
    Lyra/Utilities/Function.h
    Lyra/Utilities/GUID.h
    Lyra/Utilities/Handle.h
    Lyra/Utilities/Hash.h
    Lyra/Utilities/Logger.h
    Lyra/Utilities/Macros.h
    Lyra/Utilities/Math.h
    Lyra/Utilities/Memory.h
    Lyra/Utilities/Msgbox.h
    Lyra/Utilities/Path.h
    Lyra/Utilities/Plugin.h
    Lyra/Utilities/Pointer.h
    Lyra/Utilities/Promise.h
    Lyra/Utilities/Result.h
    Lyra/Utilities/Stdint.h
    Lyra/Utilities/Time.h
    Lyra/Utilities/String.h
    Lyra/Utilities/UUID.h

    # windowing system
    Lyra/Windowing/WSIAPI.h
    Lyra/Windowing/WSIDescs.h
    Lyra/Windowing/WSIEnums.h
    Lyra/Windowing/WSIEvent.h
    Lyra/Windowing/WSIMock.h
    Lyra/Windowing/WSIState.h
    Lyra/Windowing/WSITypes.h
    Lyra/Windowing/WSIUtils.h

    # graphics
    Lyra/Graphics/RHIAPI.h
    Lyra/Graphics/RHIDescs.h
    Lyra/Graphics/RHIEnums.h
    Lyra/Graphics/RHIError.h
    Lyra/Graphics/RHIHash.h
    Lyra/Graphics/RHIInits.h
    Lyra/Graphics/RHITypes.h
    Lyra/Graphics/RHIUtils.h
    Lyra/Graphics/RHIDiagnostics.h

    # rendering
    Lyra/Rendering/FrameArena.h
    Lyra/Rendering/Froxel.h
    Lyra/Rendering/ViewUniforms.h
    Lyra/Rendering/FrameUniforms.h
    Lyra/Rendering/SceneLighting.h
    Lyra/Rendering/FrameGraph.h
    Lyra/Rendering/Geometry.h
    Lyra/Rendering/GeometryBindGroupCache.h
    Lyra/Rendering/GeometryBufferPool.h
    Lyra/Rendering/GeometryCache.h
    Lyra/Rendering/GPUTimeline.h
    Lyra/Rendering/ResourceRetire.h
    Lyra/Rendering/FrameScheduler.h
    Lyra/Rendering/RendererTypes.h
    Lyra/Rendering/RendererSettings.h
    Lyra/Rendering/RenderEvent.h
    Lyra/Rendering/RenderVolume.h
    Lyra/Rendering/RenderFeature.h
    Lyra/Rendering/RendererAPI.h
    Lyra/Rendering/RenderPrimitive.h
    Lyra/Rendering/RenderView.h
    Lyra/Rendering/RenderViewRegistry.h
    Lyra/Rendering/PerViewResourceMap.h
    Lyra/Rendering/RenderLight.h
    Lyra/Rendering/RenderScene.h
    Lyra/Rendering/RendererManager.h
    Lyra/Rendering/SystemTextures.h
    Lyra/Rendering/SystemSamplers.h
    Lyra/Rendering/SystemResources.h
    Lyra/Rendering/ProceduralMesh.h
    Lyra/Rendering/RenderWorld.h
    Lyra/Rendering/ShadingBuffers.h
    Lyra/Rendering/MaterialShaderCompiler.h
    Lyra/Rendering/MaterialTextureTable.h
    Lyra/Rendering/Passes/Pass.h
    Lyra/Rendering/Passes/ClearPass.h
    Lyra/Rendering/Passes/DepthPrepass.h
    Lyra/Rendering/Passes/EditorGridPass.h
    Lyra/Rendering/Passes/GBufferPass.h
    Lyra/Rendering/Passes/BloomPass.h
    Lyra/Rendering/Passes/AutoExposurePass.h
    Lyra/Rendering/Passes/DepthOfFieldPass.h
    Lyra/Rendering/Passes/FXAAPass.h
    Lyra/Rendering/Passes/TonemappingPass.h
    Lyra/Rendering/Passes/VignettePass.h
    Lyra/Rendering/Passes/SkyPass.h
    Lyra/Rendering/Passes/LightCullingPass.h
    Lyra/Rendering/Passes/HiZPyramidPass.h
    Lyra/Rendering/Passes/ShadowMapPass.h
    Lyra/Rendering/Passes/ForwardPass.h
    Lyra/Rendering/Passes/OceanPass.h
    Lyra/Rendering/Passes/CloudPass.h
    Lyra/Rendering/Passes/FogPass.h
    Lyra/Rendering/Passes/VoxelGIPass.h
    Lyra/Rendering/Passes/SurfelGIPass.h
    Lyra/Rendering/Passes/DDGIPass.h
    Lyra/Rendering/Passes/SSGIPass.h
    Lyra/Rendering/Passes/GPUDrivenTypes.h
    Lyra/Rendering/Passes/GPUDrivenSettings.h
    Lyra/Rendering/Passes/GPUDrivenResources.h
    Lyra/Rendering/Passes/GPUDrivenRenderer.h
    Lyra/Rendering/Passes/PathTracerTypes.h
    Lyra/Rendering/Passes/PathTracerSettings.h
    Lyra/Rendering/Passes/PathTracerRenderer.h
    Lyra/Rendering/Features/AutoExposureFeature.h
    Lyra/Rendering/Features/BloomFeature.h
    Lyra/Rendering/Features/DeferredFeature.h
    Lyra/Rendering/Features/DepthOfFieldFeature.h
    Lyra/Rendering/Features/EditorGridFeature.h
    Lyra/Rendering/Features/ForwardFeature.h
    Lyra/Rendering/Features/FXAAFeature.h
    Lyra/Rendering/Features/GPUDrivenFeature.h
    Lyra/Rendering/Features/OceanFeature.h
    Lyra/Rendering/Features/PathTracerFeature.h
    Lyra/Rendering/Features/TAAFeature.h
    Lyra/Rendering/Features/VignetteFeature.h
    Lyra/Rendering/Features/CloudFeature.h
    Lyra/Rendering/Features/FogFeature.h
    Lyra/Rendering/Features/VoxelGIFeature.h
    Lyra/Rendering/Features/SurfelGIFeature.h
    Lyra/Rendering/Features/DDGIFeature.h
    Lyra/Rendering/Features/SSGIFeature.h

    # compiler
    Lyra/Compiler/SLCAPI.h
    Lyra/Compiler/SLCEnums.h
    Lyra/Compiler/SLCDescs.h
    Lyra/Compiler/SLCTypes.h
    Lyra/Compiler/SLCUtils.h

    # filesystem
    Lyra/FileSystem/VFSAPI.h
    Lyra/FileSystem/VFSEnums.h
    Lyra/FileSystem/VFSPath.h
    Lyra/FileSystem/VFSTypes.h
    Lyra/FileSystem/VFSUtils.h

    # asset management system
    Lyra/Assets/AMSAPI.h
    Lyra/Assets/AMSEnums.h
    Lyra/Assets/AMSPreview.h
    Lyra/Assets/AMSServer.h
    Lyra/Assets/AMSUtils.h

    # formats
    Lyra/Assets/Format/JsonAsset.h
    Lyra/Assets/Format/MaterialAsset.h
    Lyra/Assets/Format/MaterialShaderAsset.h
    Lyra/Assets/Format/MeshAsset.h
    Lyra/Assets/Format/ModelAsset.h
    Lyra/Assets/Format/SceneAsset.h
    Lyra/Assets/Format/TextAsset.h
    Lyra/Assets/Format/TextureAsset.h
    Lyra/Assets/Format/TomlAsset.h

    # runtime
    Lyra/Runtime/AppAPI.h
    Lyra/Runtime/AppDescs.h
    Lyra/Runtime/AppEnums.h
    Lyra/Runtime/AppTypes.h
    Lyra/Runtime/Application.h
    Lyra/Runtime/AssetLayer.h
    Lyra/Runtime/Project.h
    Lyra/Runtime/RenderLayer.h
    Lyra/Runtime/SceneLayer.h
    Lyra/Runtime/TimingLayer.h
    Lyra/Runtime/UILayer.h
    Lyra/Runtime/ScriptLayer.h

    # scripting
    Lyra/Scripting/Disabled.h
    Lyra/Scripting/ScriptCommandQueue.h
    Lyra/Scripting/ScriptContext.h
    Lyra/Scripting/Scripting.h
    Lyra/Scripting/ScriptQuery.h
    Lyra/Scripting/ScriptRegistry.h
    Lyra/Scripting/ScriptTypes.h

    # components
    Lyra/Components/Transform.h
    Lyra/Components/Camera.h
    Lyra/Components/Light.h
    Lyra/Components/Sun.h
    Lyra/Components/Mesh.h
    Lyra/Components/SDFVolume.h
    Lyra/Components/Water.h
    Lyra/Components/Cloudscape.h
    Lyra/Components/VolumeMedium.h

    # scene
    Lyra/Scene/SceneNode.h
    Lyra/Scene/SceneTree.h
    Lyra/Scene/World.h

    # uisystem
    Lyra/UISystem/Renderer/GUIAPI.h
    Lyra/UISystem/Renderer/GUIEnums.h
    Lyra/UISystem/Renderer/GUITypes.h
    Lyra/UISystem/Widgets/UIEnums.h
    Lyra/UISystem/Widgets/UIIcons.h
    Lyra/UISystem/Widgets/UI.h
    Lyra/UISystem/Widgets/UILayout.h
    Lyra/UISystem/Widgets/UIControls.h
    Lyra/UISystem/Widgets/UIProperty.h
    Lyra/UISystem/Widgets/UIFieldInspector.h
    Lyra/UISystem/Widgets/UITree.h
    Lyra/UISystem/Widgets/UIDock.h
    Lyra/UISystem/Widgets/UIDialog.h
)

# -----------------------------------------------------------------------------

find_package(Python3 REQUIRED COMPONENTS Interpreter)

# Out-of-tree generated umbrella headers
set(GENERATED_HEADER_DIR "${CMAKE_CURRENT_BINARY_DIR}/include")
set(GENERATED_LYRA_DIR "${GENERATED_HEADER_DIR}/Lyra")
file(MAKE_DIRECTORY "${GENERATED_LYRA_DIR}")

# Collect all engine header files to track dependencies for generation
file(GLOB_RECURSE ALL_ENGINE_HEADERS CONFIGURE_DEPENDS
  "${CMAKE_CURRENT_SOURCE_DIR}/Lyra/*.h"
  "${CMAKE_CURRENT_SOURCE_DIR}/Lyra/*.hpp"
)

set(GENERATED_UMBRELLA_HEADERS
  "${GENERATED_LYRA_DIR}/Lyra.hpp"
  "${GENERATED_LYRA_DIR}/Utilities.hpp"
  "${GENERATED_LYRA_DIR}/JobSystem.hpp"
  "${GENERATED_LYRA_DIR}/FileSystem.hpp"
  "${GENERATED_LYRA_DIR}/Assets.hpp"
  "${GENERATED_LYRA_DIR}/Geometry.hpp"
  "${GENERATED_LYRA_DIR}/Windowing.hpp"
  "${GENERATED_LYRA_DIR}/Graphics.hpp"
  "${GENERATED_LYRA_DIR}/Compiler.hpp"
  "${GENERATED_LYRA_DIR}/Physics.hpp"
  "${GENERATED_LYRA_DIR}/Audio.hpp"
  "${GENERATED_LYRA_DIR}/Components.hpp"
  "${GENERATED_LYRA_DIR}/Scene.hpp"
  "${GENERATED_LYRA_DIR}/Scripting.hpp"
  "${GENERATED_LYRA_DIR}/Rendering.hpp"
  "${GENERATED_LYRA_DIR}/UISystem.hpp"
  "${GENERATED_LYRA_DIR}/InputSystem.hpp"
  "${GENERATED_LYRA_DIR}/Runtime.hpp"
)

# Custom command: triggers automatic regeneration whenever any header changes
add_custom_command(
  OUTPUT ${GENERATED_UMBRELLA_HEADERS}
  COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/Tools/Scripts/headers.py"
          "--output" "${GENERATED_HEADER_DIR}"
  DEPENDS "${PROJECT_SOURCE_DIR}/Tools/Scripts/headers.py" ${ALL_ENGINE_HEADERS}
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  COMMENT "Generating out-of-tree umbrella headers for Lyra SDK"
  VERBATIM
)

# Target for explicit dependency tracking across CMake subdirectories
add_custom_target(lyra-headers-gen DEPENDS ${GENERATED_UMBRELLA_HEADERS})
set_target_properties(lyra-headers-gen PROPERTIES FOLDER "Toolkit")

# Also execute once during CMake configuration to guarantee files exist immediately
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/Tools/Scripts/headers.py"
            "--output" "${GENERATED_HEADER_DIR}"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
)

target_include_directories(lyra-headers INTERFACE
  $<BUILD_INTERFACE:${GENERATED_HEADER_DIR}>
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

# Export lyra-headers with its HEADERS file set
install(
  TARGETS lyra-headers
  EXPORT Lyra-EngineTargets
  FILE_SET HEADERS DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)

# Install public engine headers (full directory) and generated umbrella headers
install(
  DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/Lyra"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING
    PATTERN "*.h"
    PATTERN "*.hpp"
)

install(
  DIRECTORY "${GENERATED_HEADER_DIR}/Lyra"
  DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
  FILES_MATCHING
    PATTERN "*.h"
    PATTERN "*.hpp"
)
