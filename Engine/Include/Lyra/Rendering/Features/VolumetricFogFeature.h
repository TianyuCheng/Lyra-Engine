#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_FOG_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_FOG_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/VolumetricFogPass.h>

namespace lyra
{
    /**
     * @brief Pluggable froxel-based volumetric fog feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space (prior to clouds) and composites
     * Beer-Lambert in-scattered fog and transmittance onto SceneTargets::color.
     */
    struct VolumetricFogFeature : public RenderFeature
    {
        VolumetricFogFeature()           = default;
        ~VolumetricFogFeature() override = default;

        StringView get_name() const override { return "VolumetricFog"; }
        int priority(RenderEvent event) const override { return -10; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool override;
        auto shutdown() -> void override;
        auto resize(uint width, uint height) -> void override;

        auto inspect() -> void override;
        auto configure(const TOML& config) -> bool override;
        auto serialize() const -> TOML override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        VolumetricFogPassParams settings;

    private:
        VolumetricFogPass pass;
        GPUDevice         device;
        Compiler          compiler;
        ShaderCache*      shader_cache        = nullptr;
        FileLoader*       file_loader         = nullptr;
        GPUTextureFormat  cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        bool              initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_FOG_FEATURE_H
