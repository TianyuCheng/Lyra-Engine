#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_PATHTRACER_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_PATHTRACER_FEATURE_H

#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/PathTracerRenderer.h>

namespace lyra
{
    /**
     * @brief Reusable hardware/compute PathTracer + ReSTIR (DI/GI/PT) + Radiance Cache RenderFeature.
     *
     * Hooks RenderEvent::OPAQUE, consumes SceneTargets::color as background radiance,
     * and writes denoised/accumulated HDR radiance back into SceneTargets::color.
     */
    struct PathTracerFeature : public RenderFeature
    {
        PathTracerFeature()           = default;
        ~PathTracerFeature() override = default;

        auto get_name() const -> StringView override { return "PathTracer"; }
        int  priority(RenderEvent event) const override { return 0; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        void execute(const RenderFrameContext& ctx);

        void set_color_format(GPUTextureFormat color_fmt);
        void get_statistics(RendererStats& out_stats) const;
        bool valid() const;

    private:
        PathTracerRenderer renderer;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_PATHTRACER_FEATURE_H
