#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/FXAAPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Fast Approximate Anti-Aliasing (FXAA) feature.
     *
     * Hooks RenderEvent::OVERLAY (early, on LDR color after tonemapping) and updates SceneTargets::color.
     */
    struct FXAAFeature : public RenderFeature
    {
        FXAAFeature()           = default;
        ~FXAAFeature() override = default;

        StringView get_name() const override { return "FXAA"; }
        int priority(RenderEvent event) const override { return -100; }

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
         * @brief FrameGraph hook invoked at RenderEvent::OVERLAY.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        FXAASettings settings;

    private:
        FXAAPass         pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache  = nullptr;
        FileLoader*      file_loader   = nullptr;
        GPUTextureFormat cached_format = GPUTextureFormat::RGBA8UNORM;
        bool             initialized   = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_FXAA_FEATURE_H
