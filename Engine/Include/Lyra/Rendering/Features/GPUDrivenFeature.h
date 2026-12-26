#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_GPUDRIVEN_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_GPUDRIVEN_FEATURE_H

#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/GPUDrivenRenderer.h>

namespace lyra
{
    /**
     * @brief Reusable GPU-Driven two-phase occlusion culling, visibility buffer,
     *        compute tile shading, and meshlet RenderFeature.
     *
     * Hooks RenderEvent::OPAQUE, consumes SceneTargets + optional ShadowTargets,
     * and publishes MotionVectorTarget into frame_data.
     */
    struct GPUDrivenFeature : public RenderFeature
    {
        GPUDrivenFeature()           = default;
        ~GPUDrivenFeature() override = default;

        auto get_name() const -> StringView override { return "GPUDriven"; }
        int  priority(RenderEvent event) const override { return 0; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        void execute(const RenderFrameContext& ctx);

        void set_formats(GPUTextureFormat color_fmt, GPUTextureFormat depth_fmt);
        void set_output_mode(GPUDrivenOutputMode mode);
        void get_statistics(RendererStats& out_stats) const;
        bool valid() const;

    private:
        GPUDrivenRenderer renderer;
        GPUTextureFormat  color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat  depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_GPUDRIVEN_FEATURE_H
