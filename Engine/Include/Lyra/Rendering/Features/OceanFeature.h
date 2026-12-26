#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/OceanPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Gerstner ocean surface feature.
     *
     * Hooks RenderEvent::TRANSPARENT in HDR space and updates SceneTargets::color / depth.
     */
    struct OceanFeature : public RenderFeature
    {
        OceanFeature()           = default;
        ~OceanFeature() override = default;

        auto get_name() const -> StringView override { return "Ocean"; }
        int  priority(RenderEvent event) const override { return 0; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::TRANSPARENT.
         */
        void execute(const RenderFrameContext& ctx);

        OceanPassParams settings;

    private:
        OceanPass         pass;
        RenderInitContext init_ctx{};
        GPUTextureFormat  cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        GPUTextureFormat  cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H
