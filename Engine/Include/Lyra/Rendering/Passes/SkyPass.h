#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_SKY_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_SKY_PASS_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    /**
     * @brief Selects how the sky background pass renders the environment.
     */
    enum struct SkyMode : uint
    {
        ATMOSPHERE = 0, ///< Procedural 3-LUT physical atmospheric scattering + sun disc.
        CUBEMAP    = 1, ///< User-specified TextureCube skybox (falls back to scene.environment_map).
    };

    /**
     * @brief Outputs of the sky pass.
     */
    struct SkyData
    {
        FrameGraphHandle<FrameGraphTexture> color_output;
        FrameGraphHandle<FrameGraphTexture> depth_input;
        FrameGraphHandle<FrameGraphTexture> sky_view_input;
    };

    /**
     * @brief Parameters for recording a SkyPass into the frame graph.
     */
    struct SkyPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        SkyMode                             mode          = SkyMode::ATMOSPHERE;
        GPUTextureViewHandle                cubemap       = {}; ///< Optional override; falls back to scene.environment_map.
        float                               exposure      = 1.0f;
        float                               rotation      = 0.0f; ///< Y-axis rotation in radians.
        GPULoadOp                           depth_load_op = GPULoadOp::LOAD;
        GPULoadOp                           color_load_op = GPULoadOp::LOAD;
    };

    /**
     * @brief initialization descriptor for SkyPass.
     */
    struct SkyPassDesc
    {
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

    /**
     * @brief Composable sky background pass supporting both procedural 3-LUT atmospheric scattering
     * (Hillaire 2020 / Bruneton 2008) and user-specified cubemap environment skyboxes.
     */
    struct SkyPass
    {
    public:
        explicit SkyPass() = default;
        virtual ~SkyPass() = default;

        SkyPass(const SkyPass&)            = delete;
        SkyPass& operator=(const SkyPass&) = delete;

        SkyPass(SkyPass&&) noexcept            = default;
        SkyPass& operator=(SkyPass&&) noexcept = default;

        /**
         * @brief Initializes atmospheric LUT pipelines, cubemap skybox pipeline, textures, and samplers.
         */
        bool init(const RenderInitContext& ctx, const SkyPassDesc& desc = {});

        /**
         * @brief Safely releases GPU pipelines, LUT textures, buffers, and shader modules.
         */
        void destroy();

        /**
         * @brief Records the sky pass (and Sky-View LUT pass when in ATMOSPHERE mode) into the frame graph.
         */
        SkyData add(
            FrameGraphBuilder&   builder,
            const RenderView&    view,
            const RenderScene&   scene,
            const SkyPassParams& params);

        /**
         * @brief Convenience overload matching the legacy SkyboxPass::add signature.
         */
        SkyData add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> color_target,
            FrameGraphHandle<FrameGraphTexture> depth_target,
            const RenderView&                   view,
            const RenderScene&                  scene,
            GPULoadOp                           depth_load_op = GPULoadOp::LOAD,
            GPULoadOp                           color_load_op = GPULoadOp::LOAD,
            SkyMode                             mode          = SkyMode::ATMOSPHERE,
            GPUTextureViewHandle                cubemap       = {},
            float                               exposure      = 1.0f,
            float                               rotation      = 0.0f);

        bool valid() const { return atmosphere_pipeline.valid(); }

    private:
        void precompute_static_luts();

        SkyData add_atmosphere(
            FrameGraphBuilder&   builder,
            const RenderView&    view,
            const RenderScene&   scene,
            const SkyPassParams& params);

        SkyData add_cubemap(
            FrameGraphBuilder&   builder,
            const RenderView&    view,
            const RenderScene&   scene,
            const SkyPassParams& params,
            GPUTextureViewHandle active_cubemap);

    private:
        GPUDevice            device;
        RenderPipelineBundle atmosphere_pipeline;
        RenderPipelineBundle cubemap_pipeline;
        RenderPipelineBundle transmittance_pipeline;
        RenderPipelineBundle multiscatter_pipeline;
        RenderPipelineBundle sky_view_pipeline;
        GPUBindGroupHeap     heap;

        // 3-LUT Atmospheric Scattering Pipeline (Milestone 3, Task 3.1.1)
        // 1. Transmittance LUT (256x64)
        GPUTexture     transmittance_lut_tex;
        GPUTextureView transmittance_lut_view;

        // 2. Multi-Scattering LUT (32x32)
        GPUTexture     multiscatter_lut_tex;
        GPUTextureView multiscatter_lut_view;
        GPUBindGroup   multiscatter_bind_group;

        GPUSamplerHandle linear_sampler;

        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_SKY_PASS_H
