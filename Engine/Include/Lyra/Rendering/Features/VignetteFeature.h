#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_VIGNETTE_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_VIGNETTE_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/VignettePass.h>

namespace lyra
{
    /**
     * @brief Pluggable optical vignette post-processing feature.
     *
     * Hooks RenderEvent::POST_PROCESS on HDR scene color (display_extent) and updates SceneTargets::color.
     */
    struct VignetteFeature : public RenderFeature
    {
        VignetteFeature()           = default;
        ~VignetteFeature() override = default;

        auto get_name() const -> StringView override { return "Vignette"; }
        int  priority(RenderEvent event) const override { return 200; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::POST_PROCESS.
         */
        void execute(const RenderFrameContext& ctx);

        VignetteSettings settings;

    private:
        VignettePass     pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache  = nullptr;
        FileLoader*      file_loader   = nullptr;
        GPUTextureFormat cached_format = GPUTextureFormat::RGBA16FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_VIGNETTE_FEATURE_H
