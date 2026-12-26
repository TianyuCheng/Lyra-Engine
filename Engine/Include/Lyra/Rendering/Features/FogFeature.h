#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_FOG_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_FOG_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/FogPass.h>

namespace lyra
{
    /**
     * @brief Pluggable froxel-based volumetric fog feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space (prior to clouds) and composites
     * Beer-Lambert in-scattered fog and transmittance onto SceneTargets::color.
     */
    struct FogFeature : public RenderFeature
    {
        FogFeature()           = default;
        ~FogFeature() override = default;

        auto get_name() const -> StringView override { return "Fog"; }
        int  priority(RenderEvent event) const override { return -10; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        void execute(const RenderFrameContext& ctx);

        FogPassParams settings;

    private:
        FogPass          pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_FOG_FEATURE_H
