#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_SSGI_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_SSGI_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/SSGIPass.h>

namespace lyra
{
    /**
     * @brief Pluggable GTAO + Screen-Space Global Illumination (SSGI) feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space, computing horizon-based
     * ambient occlusion and 1-bounce screen-space indirect radiance with
     * temporal accumulation and bilateral spatial denoising.
     */
    struct SSGIFeature : public RenderFeature
    {
        SSGIFeature()           = default;
        ~SSGIFeature() override = default;

        StringView get_name() const override { return "SSGI"; }
        int        priority(RenderEvent /*event*/) const override { return -20; }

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

        SSGIPassParams settings;

    private:
        SSGIPass         pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_SSGI_FEATURE_H
