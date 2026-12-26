#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/DepthOfFieldPass.h>

namespace lyra
{
    /**
     * @brief Pluggable physical depth-of-field bokeh blur feature.
     *
     * Hooks RenderEvent::POST_PROCESS and updates SceneTargets::color.
     */
    struct DepthOfFieldFeature : public RenderFeature
    {
        DepthOfFieldFeature()           = default;
        ~DepthOfFieldFeature() override = default;

        auto get_name() const -> StringView override { return "DepthOfField"; }
        int  priority(RenderEvent event) const override { return 50; }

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

        DOFSettings settings;

    private:
        DepthOfFieldPass pass;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H
