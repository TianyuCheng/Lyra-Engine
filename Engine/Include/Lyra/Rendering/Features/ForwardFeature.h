#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_FORWARD_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_FORWARD_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/DepthPrepass.h>

namespace lyra
{
    /**
     * @brief Reusable Forward / Forward+ geometry & shading RenderFeature.
     *
     * Hooks RenderEvent::DEPTH_PREPASS (optional) and RenderEvent::OPAQUE.
     * Consumes SceneTargets, ShadowTargets, LightCullingTargets, and BackgroundState from frame_data.
     */
    struct ForwardFeature : public RenderFeature
    {
        ForwardFeature()           = default;
        ~ForwardFeature() override = default;

        StringView get_name() const override { return "Forward"; }
        int priority(RenderEvent event) const override { return 0; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr) -> bool override;
        auto shutdown() -> void override;

        auto execute_depth_prepass(const RenderFrameContext& ctx) -> void;
        auto execute_opaque(const RenderFrameContext& ctx) -> void;

        void set_geometry_cache(Ref<GeometryBindGroupCache> cache) { geometry_bind_group_cache = std::move(cache); }
        void set_depth_format(GPUTextureFormat depth_fmt) { cached_depth_format = depth_fmt; }

        bool valid() const { return forward_pass.valid(); }

        bool enable_depth_prepass = false;
        uint draw_calls           = 0;
        uint primitives_count     = 0;

    private:
        ForwardPass                 forward_pass;
        DepthPrepass                depth_prepass;
        Ref<GeometryBindGroupCache> geometry_bind_group_cache;
        GPUTextureFormat            cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_FORWARD_FEATURE_H
