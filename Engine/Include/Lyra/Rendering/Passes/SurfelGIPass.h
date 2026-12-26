#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_SURFEL_GI_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_SURFEL_GI_PASS_H

#include <Lyra/Utilities/Math.h>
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
     * @brief Parameters for a single frame of world-space Surfel GI.
     */
    struct SurfelGIPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> normal_target;
        RenderView                          view{};
        RenderScene                         scene{};
        float                               time = 0.0f;

        // World-space surfel cache configuration
        uint  max_surfels        = 32768;
        float surfel_radius      = 0.35f;
        float cell_size          = 0.50f;
        uint  rays_per_surfel    = 8;
        float temporal_blend     = 0.90f;
        float indirect_intensity = 1.0f;
        float max_ray_distance   = 24.0f;
        bool  use_ray_tracing    = true;
    };

    /**
     * @brief FrameGraph outputs from SurfelGIPass.
     */
    struct SurfelGIPassData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_tex;
        FrameGraphHandle<FrameGraphTexture> normal_tex;
        FrameGraphHandle<FrameGraphTexture> occlusion_atlas;
        FrameGraphHandle<FrameGraphTexture> gi_tex;
        FrameGraphHandle<FrameGraphTexture> color_output;
        FrameGraphHandle<FrameGraphBuffer>  surfel_buf;
        FrameGraphHandle<FrameGraphBuffer>  counter_buf;
        FrameGraphHandle<FrameGraphBuffer>  hash_buf;
        FrameGraphHandle<FrameGraphBuffer>  free_list_buf;
    };

    /**
     * @brief initialization descriptor for SurfelGIPass.
     */
    struct SurfelGIPassDesc
    {
        GPUTextureFormat color_format = GPUTextureFormat::RGBA16FLOAT;
    };

    /**
     * @brief World-space Surfel GI surface cache pass (placement, spatial hash, radiance update, evaluate).
     */
    struct SurfelGIPass
    {
    public:
        static constexpr uint HASH_BUCKETS                = 65536u;
        static constexpr uint BUCKET_SLOTS                = 64u;
        static constexpr uint OCCLUSION_ATLAS_COLS        = 256u;
        static constexpr uint OCCLUSION_TEXELS_PER_SURFEL = 6u;

        SurfelGIPass()  = default;
        ~SurfelGIPass() = default;

        SurfelGIPass(const SurfelGIPass&)            = delete;
        SurfelGIPass& operator=(const SurfelGIPass&) = delete;

        SurfelGIPass(SurfelGIPass&&) noexcept            = default;
        SurfelGIPass& operator=(SurfelGIPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx, const SurfelGIPassDesc& desc = {});
        void destroy();
        void reset_history();

        bool valid() const
        {
            return clear_hash_pipeline.valid() &&
                   hash_insert_pipeline.valid() &&
                   spawn_pipeline.valid() &&
                   update_pipeline.valid() &&
                   evaluate_pipeline.valid() &&
                   composite_pipeline.valid() &&
                   linear_sampler.valid();
        }

        auto add(FrameGraphBuilder& builder, const SurfelGIPassParams& params) -> SurfelGIPassData;

    private:
        void ensure_storage(uint max_surfels);
        void destroy_storage();

        GPUDevice        device;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;

        ComputePipelineBundle clear_hash_pipeline;
        ComputePipelineBundle hash_insert_pipeline;
        ComputePipelineBundle spawn_pipeline;
        ComputePipelineBundle update_pipeline;
        ComputePipelineBundle evaluate_pipeline;
        ComputePipelineBundle composite_pipeline;
        GPUSamplerHandle      linear_sampler;

        uint           cached_max_surfels = 0;
        uint           frame_index        = 0;
        uint           surfel_read_idx    = 0;
        bool           hash_initialized   = false;
        GPUBuffer      surfel_buffers[2];
        GPUBuffer      counter_buffer;
        GPUBuffer      hash_buffer;
        GPUBuffer      free_list_buffer;
        GPUTexture     occlusion_texture;
        GPUTextureView occlusion_view;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_SURFEL_GI_PASS_H
