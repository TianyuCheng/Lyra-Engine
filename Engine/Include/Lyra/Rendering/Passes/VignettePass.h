#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_VIGNETTE_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_VIGNETTE_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    /**
     * @brief Settings for the fullscreen vignette post-processing pass.
     */
    struct VignetteSettings
    {
        Vector2 center     = {0.5f, 0.5f};       ///< Normalized UV center of the vignette.
        Vector3 color      = {0.0f, 0.0f, 0.0f}; ///< Edge tint color (default black).
        float   intensity  = 0.4f;               ///< Vignette darkening/tinting strength [0, 1].
        float   radius     = 0.85f;              ///< Normalized radius where falloff begins.
        float   smoothness = 0.5f;               ///< Edge feathering softness [0, 1].
        float   roundness  = 1.0f;               ///< 1.0 for circular (aspect-corrected), 0.0 for elliptical.
        bool    enabled    = true;
    };

    /**
     * @brief Outputs of the vignette pass.
     */
    struct VignetteData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> color_output;
    };

    /**
     * @brief Fullscreen optical vignette post-processing raster pass.
     */
    struct VignettePass
    {
    public:
        VignettePass()  = default;
        ~VignettePass() = default;

        VignettePass(const VignettePass&)            = delete;
        VignettePass& operator=(const VignettePass&) = delete;

        VignettePass(VignettePass&&) noexcept            = default;
        VignettePass& operator=(VignettePass&&) noexcept = default;

        /**
         * @brief Initializes vignette pipeline and sampler for the specified output format.
         */
        bool init(
            GPUDevice              device,
            Compiler               compiler,
            const SystemResources& system_resources,
            GPUTextureFormat       output_format = GPUTextureFormat::RGBA8UNORM,
            ShaderCache*           shader_cache  = nullptr,
            FileLoader*            file_loader   = nullptr);

        /**
         * @brief Releases GPU pipeline and sampler resources.
         */
        void destroy();

        bool valid() const { return pipeline.valid(); }

        /**
         * @brief Records the vignette pass into the FrameGraph builder.
         */
        auto add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> input_color,
            GPUExtent2D                         extent,
            GPUTextureFormat                    format        = GPUTextureFormat::RGBA8UNORM,
            const VignetteSettings&             settings      = {},
            FrameGraphHandle<FrameGraphTexture> output_target = {}) -> VignetteData;

    private:
        struct alignas(16) VignettePushConstants
        {
            Vector4 color_intensity = {0.0f, 0.0f, 0.0f, 0.4f};
            Vector2 center          = {0.5f, 0.5f};
            float   radius          = 0.85f;
            float   smoothness      = 0.5f;
            float   roundness       = 1.0f;
            float   aspect          = 1.0f;
            Vector2 padding         = {0.0f, 0.0f};
        };

        static_assert(sizeof(VignettePushConstants) == 48, "VignettePushConstants must be 48 bytes");

        GPUDevice            device;
        RenderPipelineBundle pipeline;
        GPUSamplerHandle     linear_sampler;
        GPUTextureFormat     cached_output_format = GPUTextureFormat::RGBA8UNORM;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_VIGNETTE_PASS_H
