#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/AutoExposurePass.h>

namespace lyra
{
    /**
     * @brief Pluggable histogram auto-exposure and eye adaptation feature.
     *
     * Hooks RenderEvent::POST_PROCESS (early) and publishes AutoExposureTarget into frame_data.
     */
    struct AutoExposureFeature : public RenderFeature
    {
        AutoExposureFeature()           = default;
        ~AutoExposureFeature() override = default;

        auto get_name() const -> StringView override { return "AutoExposure"; }
        int  priority(RenderEvent event) const override { return -100; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::POST_PROCESS.
         */
        void execute(const RenderFrameContext& ctx);

        AutoExposureSettings settings;

    private:
        AutoExposurePass pass;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H
