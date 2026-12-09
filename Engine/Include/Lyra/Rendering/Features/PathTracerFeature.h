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

        StringView get_name() const override { return "PathTracer"; }
        int priority(RenderEvent event) const override { return 0; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr) -> bool override;
        auto shutdown() -> void override;
        auto resize(uint width, uint height) -> void override;

        auto inspect() -> void override;
        auto configure(const TOML& config) -> bool override;
        auto serialize() const -> TOML override;

        auto execute(const RenderFrameContext& ctx) -> void;

        void set_color_format(GPUTextureFormat color_fmt);
        void get_statistics(RendererStats& out_stats) const;
        bool valid() const;

    private:
        PathTracerRenderer renderer;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_PATHTRACER_FEATURE_H
