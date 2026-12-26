#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/PerViewResourceMap.h>

namespace lyra
{
    /**
     * @brief Settings for Temporal Anti-Aliasing (TAA).
     */
    struct TAASettings
    {
        float blend_factor   = 0.08f; // current frame blend weight for stationary pixels
        float variance_gamma = 1.25f; // YCoCg neighborhood variance AABB scale
        bool  enabled        = true;
    };

    /**
     * @brief FrameGraph outputs of the TAA pass.
     */
    struct TAAData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_input;
        FrameGraphHandle<FrameGraphTexture> motion_input;
        FrameGraphHandle<FrameGraphTexture> history_input;
        FrameGraphHandle<FrameGraphTexture> color_output;
    };

    /**
     * @brief Temporal Anti-Aliasing (TAA) compute pass with ping-pong HDR history buffers.
     */
    struct TAAPass
    {
    public:
        TAAPass()  = default;
        ~TAAPass() = default;

        TAAPass(const TAAPass&)            = delete;
        TAAPass& operator=(const TAAPass&) = delete;

        TAAPass(TAAPass&&) noexcept            = default;
        TAAPass& operator=(TAAPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx);
        void destroy();
        void reset_history();
        void reset_history(RenderViewID view_id);
        void gc_histories(ulong max_unused_frames = 120, ResourceRetire* retire = nullptr);

        bool valid() const { return pipeline.valid(); }

        auto add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> input_color,
            FrameGraphHandle<FrameGraphTexture> depth_buffer,
            FrameGraphHandle<FrameGraphTexture> motion_vectors,
            GPUExtent2D                         extent,
            const TAASettings&                  settings = {},
            RenderViewID                        view_id  = {},
            ResourceRetire*                     retire   = nullptr) -> TAAData;

    private:
        struct TAAHistory
        {
            GPUTexture     textures[2];
            GPUTextureView views[2];
            uint           index = 0;
            bool           valid = false;
        };

        auto create_history(GPUExtent2D extent) -> TAAHistory;
        void retire_history(TAAHistory& history, ResourceRetire* retire);

        struct alignas(16) TAAPushConstants
        {
            Vector2 inv_screen_size;
            uint    screen_width   = 0;
            uint    screen_height  = 0;
            float   blend_factor   = 0.08f;
            float   variance_gamma = 1.25f;
            uint    history_valid  = 0;
            float   padding        = 0.0f;
        };

        static_assert(sizeof(TAAPushConstants) == 32, "TAAPushConstants must be 32 bytes");

        GPUDevice                      device;
        ComputePipelineBundle          pipeline;
        GPUSamplerHandle               linear_sampler;
        PerViewResourceMap<TAAHistory> view_histories;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H
