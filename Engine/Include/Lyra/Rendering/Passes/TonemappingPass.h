#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_TONEMAPPING_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_TONEMAPPING_PASS_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/RendererSettings.h>

namespace lyra
{
    struct SystemTextures;
    using lyra::TonemappingSettings;

    /**
     * @brief outputs of the tonemapping pass.
     */
    struct TonemappingData
    {
        FrameGraphHandle<FrameGraphTexture> hdr_input;
        FrameGraphHandle<FrameGraphTexture> exposure_input;
        FrameGraphHandle<FrameGraphTexture> ldr_output;
    };

    /**
     * @brief initialization descriptor for TonemappingPass.
     */
    struct TonemappingPassDesc
    {
        GPUTextureFormat output_format = GPUTextureFormat::RGBA8UNORM;
        TonemapOperator  op            = TonemapOperator::ACES;
    };

    /**
     * @brief Tonemapping pass maps high dynamic range (HDR) radiance values
     * to standard low dynamic range (LDR) display color space with bloom composition,
     * auto exposure, and AgX / ACES tone curve reproduction.
     */
    struct TonemappingPass
    {
    public:
        TonemappingPass()  = default;
        ~TonemappingPass() = default;

        TonemappingPass(const TonemappingPass&)            = delete;
        TonemappingPass& operator=(const TonemappingPass&) = delete;

        TonemappingPass(TonemappingPass&&) noexcept            = default;
        TonemappingPass& operator=(TonemappingPass&&) noexcept = default;

        /**
         * @brief initializes tonemapping pipeline and sampler.
         */
        bool init(const RenderInitContext& ctx, const TonemappingPassDesc& desc = {});

        /**
         * @brief safely destroys GPU pipeline and sampler states.
         */
        void destroy();

        /**
         * @brief records the tonemapping pass into the frame graph builder.
         */
        auto add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> hdr_input,
            GPUExtent2D                         extent,
            FrameGraphHandle<FrameGraphTexture> exposure_input = {},
            const TonemappingSettings&          settings       = {},
            GPUTextureFormat                    output_format  = GPUTextureFormat::RGBA8UNORM,
            FrameGraphHandle<FrameGraphTexture> output_target  = {}) -> TonemappingData;

        bool valid() const { return pipeline.valid(); }

    private:
        GPUDevice            device;
        Compiler             compiler;
        RenderPipelineBundle pipeline;
        GPUSamplerHandle     sampler{};

        // non-owning fallback 1x1 views and samplers from SystemResources
        SystemResources      cached_system_resources{};
        ShaderCache*         cached_shader_cache = nullptr;
        FileLoader*          cached_file_loader  = nullptr;
        GPUTextureViewHandle default_exposure_view{};

        GPUTextureFormat cached_output_format = GPUTextureFormat::RGBA8UNORM;
        TonemapOperator  cached_operator      = TonemapOperator::ACES;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_TONEMAPPING_PASS_H
