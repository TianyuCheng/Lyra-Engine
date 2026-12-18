#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDERER_TYPES_H
#define LYRA_ENGINE_RENDERING_RENDERER_TYPES_H

#include <Lyra/Utilities/Enums.h>
#include <Lyra/Utilities/Handle.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/BitFlags.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    struct FileLoader;
    struct ShaderCache;
    struct SystemTextures;
    struct SystemSamplers;
    struct MaterialTextureTable;

    /**
     * @brief available renderer backend implementations.
     */
    enum struct RendererBackend : uint
    {
        FORWARD,
        DEFERRED,
        GPU_DRIVEN,
        PATH_TRACER,
    };

    constexpr CString to_string(RendererBackend backend)
    {
        switch (backend) {
            case RendererBackend::FORWARD:
                return "Forward";
            case RendererBackend::DEFERRED:
                return "Deferred";
            case RendererBackend::GPU_DRIVEN:
                return "GPUDriven";
            case RendererBackend::PATH_TRACER:
                return "PathTracer";
        }
        return "Unknown";
    }

    constexpr CString get_renderer_plugin_name(RendererBackend backend)
    {
        switch (backend) {
            case RendererBackend::FORWARD:
                return "lyra-forward";
            case RendererBackend::DEFERRED:
                return "lyra-deferred";
            case RendererBackend::GPU_DRIVEN:
                return "lyra-gpudriven";
            case RendererBackend::PATH_TRACER:
                return "lyra-pathtracer";
        }
        return "";
    }

    inline Optional<RendererBackend> to_renderer_backend(StringView name)
    {
        if (name.starts_with("lyra-")) {
            name.remove_prefix(5);
        }
        return parse_enum<RendererBackend>(name);
    }

    /**
     * @brief capabilities and supported features of a renderer.
     */
    enum struct RendererCapabilityFlag : uint
    {
        NONE                = 0,
        RASTERIZATION       = 1 << 0,
        COMPUTE_CULLING     = 1 << 1,
        MESH_SHADERS        = 1 << 2,
        HARDWARE_RAYTRACING = 1 << 3,
        ACCUMULATION        = 1 << 4,
        POST_PROCESSING     = 1 << 5,
        DEBUG_VISUALIZATION = 1 << 6,
    };

    /**
     * @brief geometric primitive presentations supported by a renderer.
     */
    enum struct PrimitiveSupport : uint
    {
        NONE           = 0,
        MESH           = 1 << 0, ///< traditional indexed vbo/ibo
        MESHLET        = 1 << 1, ///< meshlet / cluster geometry
        SDF            = 1 << 2, ///< signed distance field analytic / volume
        BVH            = 1 << 3, ///< bottom/top level acceleration structures
        GAUSSIAN_SPLAT = 1 << 4, ///< 3d gaussian splatting point clouds
    };

    ENABLE_BIT_FLAGS(RendererCapabilityFlag);
    ENABLE_BIT_FLAGS(PrimitiveSupport);

    using RendererCapabilityFlags = BitFlags<RendererCapabilityFlag>;
    using PrimitiveSupports       = BitFlags<PrimitiveSupport>;

    /**
     * @brief Hard hardware/device requirements declared by a renderer plugin.
     */
    struct RendererRequirements
    {
        Vector<GPUFeatureName> required_gpu_features = {};
    };

    /**
     * @brief Check whether a GPU device satisfies all hard renderer requirements.
     */
    inline Result<void> check_renderer_requirements(const RendererRequirements& reqs, const GPUDevice& device)
    {
        if (!device.valid()) {
            return {};
        }
        for (GPUFeatureName feature : reqs.required_gpu_features) {
            if (auto member = find_feature_member(feature)) {
                if (!(device.features.*member)) {
                    return make_unexpected("GPU device lacks required feature {}", to_string(feature));
                }
            }
        }
        return {};
    }

    /**
     * @brief reported capabilities of a renderer plugin.
     */
    struct RendererCapabilities
    {
        RendererCapabilityFlags features               = RendererCapabilityFlag::NONE;
        PrimitiveSupports       supported_primitives   = PrimitiveSupport::NONE;
        uint                    max_directional_lights = 4;
        uint                    max_local_lights       = 4096;
        uint                    max_samples_per_pixel  = 1;
        bool                    supports_hdr           = true;
    };

    /**
     * @brief Constrain a renderer's declared capabilities against actual GPU hardware support.
     *        Hardware-dependent flags (e.g. MESH_SHADERS, HARDWARE_RAYTRACING, BVH) are cleared
     *        when the active GPU device does not support the underlying hardware features.
     */
    inline RendererCapabilities resolve_renderer_capabilities(const RendererCapabilities& declared, const GPUSupportedFeatures& hardware)
    {
        RendererCapabilities resolved = declared;
        if (!hardware.mesh_shader) {
            resolved.features.unset(RendererCapabilityFlag::MESH_SHADERS);
        }
        if (!hardware.acceleration_structure || (!hardware.ray_query && !hardware.raytracing_pipeline)) {
            resolved.features.unset(RendererCapabilityFlag::HARDWARE_RAYTRACING);
        }
        if (!hardware.acceleration_structure) {
            resolved.supported_primitives.unset(PrimitiveSupport::BVH);
        }
        return resolved;
    }

    /**
     * @brief runtime universal rendering telemetry and profiling statistics.
     */
    struct RendererStats
    {
        float gpu_time_ms      = 0.0f;
        float cpu_time_ms      = 0.0f;
        uint  draw_calls       = 0;
        uint  dispatch_calls   = 0;
        uint  primitives_count = 0; // triangles, meshlets, or splats
    };

    /**
     * @brief initialization descriptor for a renderer instance.
     */
    struct RendererDescriptor
    {
        GPUDevice             device;
        Compiler              compiler;
        ShaderCache*          shader_cache      = nullptr;
        FileLoader*           file_loader       = nullptr;
        SystemTextures*       system_textures   = nullptr;
        SystemSamplers*       system_samplers   = nullptr;
        MaterialTextureTable* material_textures = nullptr;
        GPUTextureFormat      color_format      = GPUTextureFormat::BGRA8UNORM;
        GPUTextureFormat      depth_format      = GPUTextureFormat::DEPTH32FLOAT;
        GPUExtent2D           initial_extent{1280, 720};

        SystemResources get_system_resources() const { return {system_textures, system_samplers, material_textures}; }
    };

    struct RendererInstance;
    using RendererHandle = TypedPointerHandle<RendererInstance>;

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDERER_TYPES_H
