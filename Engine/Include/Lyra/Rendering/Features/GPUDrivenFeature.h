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

        StringView get_name() const override { return "GPUDriven"; }
        int priority(RenderEvent event) const override { return 0; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr) -> bool override;
        auto shutdown() -> void override;
        auto resize(uint width, uint height) -> void override;

        auto inspect() -> void override;
        auto configure(const TOML& config) -> bool override;
        auto serialize() const -> TOML override;

        auto execute(const RenderFrameContext& ctx) -> void;

        void set_formats(GPUTextureFormat color_fmt, GPUTextureFormat depth_fmt);
        void get_statistics(RendererStats& out_stats) const;
        bool valid() const;

    private:
        GPUDrivenRenderer renderer;
        GPUTextureFormat  color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat  depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_GPUDRIVEN_FEATURE_H
