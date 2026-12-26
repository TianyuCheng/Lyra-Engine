#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/TAAPass.h>
#include <Lyra/Rendering/Passes/MotionVectorPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Temporal Anti-Aliasing feature composing MotionVectorPass and TAAPass.
     *
     * Hooks RenderEvent::UPSCALE. If the active renderer already published a MotionVectorTarget
     * into frame_data (e.g., GPUDriven visibility motion vectors), it reuses that buffer;
     * otherwise it generates screen-space motion vectors via MotionVectorPass.
     */
    struct TAAFeature : public RenderFeature
    {
        TAAFeature()           = default;
        ~TAAFeature() override = default;

        auto get_name() const -> StringView override { return "TAA"; }
        int  priority(RenderEvent event) const override { return 0; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::UPSCALE.
         */
        void execute(const RenderFrameContext& ctx);

        TAASettings settings;

    private:
        MotionVectorPass motion_vector_pass;
        TAAPass          taa_pass;
        GPUDevice        device;
        Compiler         compiler;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H
