#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GAUSSIAN_SPLAT_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_GAUSSIAN_SPLAT_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/Passes/GPUSortPass.h>

namespace lyra
{
    /**
     * @brief Runtime parameters and inputs for rendering 3D Gaussian Splatting primitives.
     */
    struct GaussianSplatPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        RenderView                          view;
        RenderScene                         scene;
        float                               opacity_scale         = 1.0f;
        uint                                max_sh_degree         = GAUSSIAN_SPLAT_MAX_SH_DEGREE;
        GPULoadOp                           color_load_op         = GPULoadOp::LOAD;
        GPULoadOp                           depth_load_op         = GPULoadOp::LOAD;
        View<uint>                          visible_splat_indices = {};
        bool                                has_visibility        = false;
    };

    /**
     * @brief Output handles of the 3D Gaussian Splatting pass.
     */
    struct GaussianSplatPassData
    {
        FrameGraphHandle<FrameGraphTexture> color_output;
        FrameGraphHandle<FrameGraphTexture> depth_output;
    };

    /**
     * @brief initialization descriptor for GaussianSplatPass.
     */
    struct GaussianSplatPassDesc
    {
        GPUTextureFormat           color_format = GPUTextureFormat::RGBA16FLOAT;
        Optional<GPUTextureFormat> depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

    /**
     * @brief GPU-driven 3D Gaussian Splatting pass (frustum cull + radix depth sort + EWA splat rasterization).
     */
    struct GaussianSplatPass
    {
    public:
        GaussianSplatPass()          = default;
        virtual ~GaussianSplatPass() = default;

        GaussianSplatPass(const GaussianSplatPass&)            = delete;
        GaussianSplatPass& operator=(const GaussianSplatPass&) = delete;

        GaussianSplatPass(GaussianSplatPass&&) noexcept            = default;
        GaussianSplatPass& operator=(GaussianSplatPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx, const GaussianSplatPassDesc& desc = {});
        void destroy();

        bool valid() const
        {
            return cull_pipeline.valid() && render_pipeline.valid() && radix_sort.valid();
        }

        auto add(FrameGraphBuilder& builder, const GaussianSplatPassParams& params) -> GaussianSplatPassData;

    private:
        void ensure_capacity(uint max_splats);
        void destroy_scratch();

        GPUDevice                  device;
        GPUTextureFormat           cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        Optional<GPUTextureFormat> cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
        ComputePipelineBundle      cull_pipeline;
        RenderPipelineBundle       render_pipeline;
        RadixSortPass              radix_sort;
        GPUBuffer                  sort_keys;
        GPUBuffer                  sort_values;
        GPUBuffer                  visible_count;
        GPUBuffer                  draw_indirect_args;
        GPUBuffer                  dummy_sh_rest;
        uint                       splat_capacity = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GAUSSIAN_SPLAT_PASS_H
