#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_CLOUD_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_CLOUD_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/VolumetricCloudPass.h>

namespace lyra
{
    /**
     * @brief Pluggable real-time volumetric cloudscape feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space and updates SceneTargets::color.
     */
    struct VolumetricCloudFeature : public RenderFeature
    {
        VolumetricCloudFeature()           = default;
        ~VolumetricCloudFeature() override = default;

        StringView get_name() const override { return "VolumetricClouds"; }
        int priority(RenderEvent event) const override { return 0; }

        auto bind(RenderFeatureSet& features) -> void override;
        auto init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) -> bool override;
        auto shutdown() -> void override;

        auto inspect() -> void override;
        auto configure(const TOML& config) -> bool override;
        auto serialize() const -> TOML override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::SHADOW.
         */
        auto execute_shadow(const RenderFrameContext& ctx) -> void;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        VolumetricCloudPassParams settings;

    private:
        VolumetricCloudPass pass;
        GPUDevice           device;
        Compiler            compiler;
        ShaderCache*        shader_cache        = nullptr;
        FileLoader*         file_loader         = nullptr;
        GPUTextureFormat    cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        bool                initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_VOLUMETRIC_CLOUD_FEATURE_H
