#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/OceanPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Gerstner ocean surface feature.
     *
     * Hooks RenderEvent::TRANSPARENT in HDR space and updates SceneTargets::color / depth.
     */
    struct OceanFeature : public RenderFeature
    {
        OceanFeature()           = default;
        ~OceanFeature() override = default;

        StringView get_name() const override { return "Ocean"; }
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
         * @brief FrameGraph hook invoked at RenderEvent::TRANSPARENT.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        OceanPassParams settings;

    private:
        OceanPass        pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
        bool             initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_OCEAN_FEATURE_H
