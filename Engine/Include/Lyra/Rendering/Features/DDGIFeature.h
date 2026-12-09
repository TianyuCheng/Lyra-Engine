#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_DDGI_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_DDGI_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/DDGIPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Dynamic Diffuse Global Illumination (DDGI) feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space and composites indirect
     * irradiance evaluated from the world-space DDGI probe volume onto SceneTargets::color.
     */
    struct DDGIFeature : public RenderFeature
    {
        DDGIFeature()           = default;
        ~DDGIFeature() override = default;

        StringView get_name() const override { return "DDGI"; }
        int priority(RenderEvent event) const override { return -25; }

        void bind(RenderFeatureSet& features) override;
        bool init(
            GPUDevice    device,
            Compiler     compiler,
            ShaderCache* shader_cache = nullptr,
            FileLoader*  file_loader  = nullptr) override;
        void shutdown() override;
        void resize(uint width, uint height) override;

        void inspect() override;
        bool configure(const TOML& config) override;
        auto serialize() const -> TOML override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OPAQUE_POST.
         */
        void execute(const RenderFrameContext& ctx);

        DDGIPassParams settings;

    private:
        DDGIPass         pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        bool             initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_DDGI_FEATURE_H
