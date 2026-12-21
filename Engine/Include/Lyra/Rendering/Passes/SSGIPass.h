#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_SSGI_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_SSGI_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/PerViewResourceMap.h>

namespace lyra
{
    /**
     * @brief Debug visualization modes for GTAO + Screen-Space GI.
     */
    enum struct SSGIDebugMode : uint
    {
        COMPOSITE = 0, ///< Full composite (AO + 1-bounce SSGI).
        AO_ONLY   = 1, ///< Visualize GTAO ambient occlusion factor.
        GI_ONLY   = 2, ///< Visualize 1-bounce indirect radiance.
    };

    /**
     * @brief Parameters for a single frame of GTAO + Screen-Space GI.
     */
    struct SSGIPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> normal_target;
        FrameGraphHandle<FrameGraphTexture> albedo_target;
        FrameGraphHandle<FrameGraphTexture> motion_target;
        RenderView                          view{};

        float         radius             = 3.0f;  ///< World-space horizon search radius in meters.
        float         thickness          = 0.45f; ///< Depth thickness tolerance to avoid false occlusion.
        float         ao_intensity       = 0.8f;  ///< Ambient occlusion strength [0, 2].
        float         indirect_intensity = 1.2f;  ///< Indirect diffuse bounce multiplier [0, 5].
        float         temporal_blend     = 0.85f; ///< Temporal history blend factor [0, 0.98].
        uint          num_directions     = 4u;    ///< Screen-space slice directions [1, 8].
        uint          num_steps          = 8u;    ///< Horizon march steps per direction side [2, 16].
        SSGIDebugMode debug_mode         = SSGIDebugMode::COMPOSITE;
    };

    /**
     * @brief FrameGraph outputs from SSGIPass.
     */
    struct SSGIPassData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_tex;
        FrameGraphHandle<FrameGraphTexture> normal_tex;
        FrameGraphHandle<FrameGraphTexture> albedo_tex;
        FrameGraphHandle<FrameGraphTexture> motion_tex;
        FrameGraphHandle<FrameGraphTexture> raw_ssgi_tex;
        FrameGraphHandle<FrameGraphTexture> accum_ssgi_tex;
        FrameGraphHandle<FrameGraphTexture> spatial_ssgi_tex;
        FrameGraphHandle<FrameGraphTexture> history_read_tex;
        FrameGraphHandle<FrameGraphTexture> history_write_tex;
        FrameGraphHandle<FrameGraphTexture> prev_depth_read_tex;
        FrameGraphHandle<FrameGraphTexture> prev_depth_write_tex;
        FrameGraphHandle<FrameGraphTexture> color_output;
    };

    /**
     * @brief initialization descriptor for SSGIPass.
     */
    struct SSGIPassDesc
    {
        GPUTextureFormat color_format = GPUTextureFormat::RGBA16FLOAT;
    };

    /**
     * @brief Screen-space GTAO + 1-bounce indirect GI pass with temporal accumulation and bilateral filtering.
     */
    struct SSGIPass
    {
    public:
        SSGIPass()  = default;
        ~SSGIPass() = default;

        SSGIPass(const SSGIPass&)            = delete;
        SSGIPass& operator=(const SSGIPass&) = delete;

        SSGIPass(SSGIPass&&) noexcept            = default;
        SSGIPass& operator=(SSGIPass&&) noexcept = default;

        /**
         * @brief Initializes compute pipelines, samplers, and fallback textures.
         */
        bool init(const RenderInitContext& ctx, const SSGIPassDesc& desc = {});

        /**
         * @brief Releases all owned GPU pipelines and history textures.
         */
        void destroy();

        /**
         * @brief Invalidates temporal history (e.g. on camera cut or resize).
         */
        void reset_history();
        void reset_history(RenderViewID view_id);
        void gc_histories(ulong max_unused_frames = 120, ResourceRetire* retire = nullptr);

        bool valid() const
        {
            return gtao_pipeline.valid() &&
                   temporal_pipeline.valid() &&
                   spatial_pipeline.valid() &&
                   composite_pipeline.valid() &&
                   linear_sampler.valid() &&
                   point_sampler.valid();
        }

        /**
         * @brief Records GTAO, temporal, spatial, and composite passes into the FrameGraph.
         */
        auto add(FrameGraphBuilder& builder, const SSGIPassParams& params, ResourceRetire* retire = nullptr) -> SSGIPassData;

    private:
        struct SSGIHistory
        {
            GPUTexture     history_textures[2];
            GPUTextureView history_views[2];
            GPUTexture     prev_depth_textures[2];
            GPUTextureView prev_depth_views[2];
            uint           index       = 0u;
            bool           valid       = false;
            uint           frame_index = 0u;
        };

        auto create_history(GPUExtent2D extent) -> SSGIHistory;
        void retire_history(SSGIHistory& history, ResourceRetire* retire);

        GPUDevice        device;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;

        ComputePipelineBundle gtao_pipeline;
        ComputePipelineBundle temporal_pipeline;
        ComputePipelineBundle spatial_pipeline;
        ComputePipelineBundle composite_pipeline;

        GPUSamplerHandle linear_sampler;
        GPUSamplerHandle point_sampler;
        GPUTexture       fallback_motion_tex;
        GPUTextureView   fallback_motion_view;

        PerViewResourceMap<SSGIHistory> view_histories;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_SSGI_PASS_H
