#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_DEFERRED_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_DEFERRED_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/GBufferPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

namespace lyra
{
    /**
     * @brief Reusable Deferred GBuffer + Clustered Lighting RenderFeature.
     *
     * Hooks RenderEvent::OPAQUE, consumes SceneTargets, ShadowTargets, and
     * LightCullingTargets from frame_data, and writes lit HDR pixels into SceneTargets::color.
     */
    struct DeferredFeature : public RenderFeature
    {
        DeferredFeature()           = default;
        ~DeferredFeature() override = default;

        StringView get_name() const override { return "Deferred"; }
        int priority(RenderEvent event) const override { return 0; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr) -> bool override;
        auto shutdown() -> void override;

        auto execute(const RenderFrameContext& ctx) -> void;

        void set_depth_format(GPUTextureFormat depth_fmt) { cached_depth_format = depth_fmt; }
        bool valid() const { return gbuffer_pass.valid() && lighting_pipeline.valid(); }

        uint draw_calls       = 0;
        uint primitives_count = 0;

    private:
        GPUDevice        device;
        Compiler         compiler;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;

        GBufferPass      gbuffer_pass;
        LightCullingPass fallback_culling_pass;

        GPUShaderModule                  vshader;
        GPUShaderModule                  fshader;
        GPUPipelineLayout                lighting_playout;
        GPURenderPipeline                lighting_pipeline;
        Vector<GPUBindGroupLayoutHandle> blayouts;

        GPUSampler     shadow_sampler;
        GPUTexture     default_shadow_map;
        GPUTextureView default_shadow_view;
        GPUTexture     default_spot_shadow_map;
        GPUTextureView default_spot_shadow_view;
        GPUTexture     default_point_shadow_map;
        GPUTextureView default_point_shadow_view;
        GPUBuffer      default_spot_shadows_buffer;
        GPUSampler     environment_sampler;
        GPUTexture     default_env_map;
        GPUTextureView default_env_view;
        GPUTexture     default_brdf_lut;
        GPUTextureView default_brdf_lut_view;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_DEFERRED_FEATURE_H
