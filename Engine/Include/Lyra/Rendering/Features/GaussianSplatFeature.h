#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_GAUSSIAN_SPLAT_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_GAUSSIAN_SPLAT_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/GaussianSplatPass.h>

namespace lyra
{
    /**
     * @brief Pluggable 3D Gaussian Splatting render feature.
     *
     * Hooks RenderEvent::TRANSPARENT in HDR space, culling, sorting, and compositing
     * `RenderScene::gaussian_splats` onto `SceneTargets::color` against `SceneTargets::depth`.
     */
    struct GaussianSplatFeature : public RenderFeature
    {
        GaussianSplatFeature()           = default;
        ~GaussianSplatFeature() override = default;

        auto get_name() const -> StringView override { return "GaussianSplat"; }
        int  priority(RenderEvent /*event*/) const override { return 10; }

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

        GaussianSplatPassParams settings;

    private:
        GaussianSplatPass          pass;
        RenderInitContext          init_ctx{};
        GPUTextureFormat           cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        Optional<GPUTextureFormat> cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_GAUSSIAN_SPLAT_FEATURE_H
