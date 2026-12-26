#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/FXAAPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Fast Approximate Anti-Aliasing (FXAA) feature.
     *
     * Hooks RenderEvent::OVERLAY (early, on LDR color after tonemapping) and updates SceneTargets::color.
     */
    struct FXAAFeature : public RenderFeature
    {
        FXAAFeature()           = default;
        ~FXAAFeature() override = default;

        auto get_name() const -> StringView override { return "FXAA"; }
        int  priority(RenderEvent event) const override { return -100; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OVERLAY.
         */
        void execute(const RenderFrameContext& ctx);

        FXAASettings settings;

    private:
        FXAAPass          pass;
        RenderInitContext init_ctx{};
        GPUTextureFormat  cached_format = GPUTextureFormat::RGBA8UNORM;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H
