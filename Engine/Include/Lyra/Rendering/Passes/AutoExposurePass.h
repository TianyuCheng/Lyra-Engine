#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_AUTO_EXPOSURE_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_AUTO_EXPOSURE_PASS_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/PerViewResourceMap.h>

namespace lyra
{
    /**
     * @brief Exposure adaptation texture published in frame_data for tonemapping.
     */
    struct AutoExposureTarget
    {
        FrameGraph::TextureHandle exposure_data;
    };

    /**
     * @brief settings for the histogram auto-exposure and eye adaptation pass.
     */
    struct AutoExposureSettings
    {
        float min_ev       = -4.0f; // minimum EV100 clamp (darkness limit)
        float max_ev       = 16.0f; // maximum EV100 clamp (bright sunlight limit)
        float speed_up     = 3.0f;  // adaptation speed from dark to bright (faster)
        float speed_down   = 1.0f;  // adaptation speed from bright to dark (slower)
        float low_percent  = 0.10f; // low percentile to ignore (discard darkest 10%)
        float high_percent = 0.90f; // high percentile to ignore (discard brightest 10%)
        bool  enabled      = true;  // auto exposure toggle
    };

    /**
     * @brief outputs of the auto exposure pass.
     */
    struct AutoExposureData
    {
        FrameGraphHandle<FrameGraphTexture> hdr_input;
        FrameGraphHandle<FrameGraphTexture> exposure_data; // 1x1 texture containing { exposure_scale, ev100, avg_luminance, 1.0 }
    };

    /**
     * @brief 64-bin luminance histogram compute pass + temporal eye adaptation.
     */
    struct AutoExposurePass
    {
    public:
        explicit AutoExposurePass() = default;
        ~AutoExposurePass()         = default;

        AutoExposurePass(const AutoExposurePass&)            = delete;
        AutoExposurePass& operator=(const AutoExposurePass&) = delete;

        AutoExposurePass(AutoExposurePass&&) noexcept            = default;
        AutoExposurePass& operator=(AutoExposurePass&&) noexcept = default;

        bool init(const RenderInitContext& ctx);
        void destroy();

        bool valid() const { return histogram_pipeline.valid() && adapt_pipeline.valid(); }

        AutoExposureData add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> hdr_input,
            GPUExtent2D                         extent,
            float                               delta_time,
            const AutoExposureSettings&         settings = {},
            RenderViewID                        view_id  = {},
            ResourceRetire*                     retire   = nullptr);

        void gc_exposures(ulong max_unused_frames = 120, ResourceRetire* retire = nullptr);

        [[nodiscard]] GPUTexture get_exposure_texture(RenderViewID view_id = {}) const;
        [[nodiscard]] GPUTextureView get_exposure_view(RenderViewID view_id = {}) const;

    private:
        struct ExposureState
        {
            GPUTexture     texture;
            GPUTextureView view;
        };

        ExposureState create_exposure_state();
        void retire_exposure_state(ExposureState& state, ResourceRetire* retire);
        struct alignas(16) AutoExposurePushConstants
        {
            float min_ev        = -4.0f;
            float max_ev        = 16.0f;
            float speed_up      = 3.0f;
            float speed_down    = 1.0f;
            float low_percent   = 0.10f;
            float high_percent  = 0.90f;
            float delta_time    = 0.016f;
            uint  pixel_count   = 0;
            uint  screen_width  = 0;
            uint  screen_height = 0;
            float padding[2]    = {0.0f, 0.0f};
        };

        static_assert(sizeof(AutoExposurePushConstants) == 48, "AutoExposurePushConstants must be 48 bytes");

        GPUDevice             device;
        ComputePipelineBundle histogram_pipeline;
        ComputePipelineBundle adapt_pipeline;

        // persistent state across frames
        GPUBuffer                         histogram_buffer; // 64 uints (256 bytes)
        PerViewResourceMap<ExposureState> view_exposures;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_AUTO_EXPOSURE_PASS_H
