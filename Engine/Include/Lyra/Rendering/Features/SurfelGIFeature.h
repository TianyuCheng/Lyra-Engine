#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_SURFEL_GI_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_SURFEL_GI_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/SurfelGIPass.h>

namespace lyra
{
    /**
     * @brief Pluggable world-space Surfel GI (surface cache) feature.
     *
     * Hooks RenderEvent::OPAQUE_POST in HDR space and composites indirect
     * irradiance evaluated from world-space surfels onto SceneTargets::color.
     */
    struct SurfelGIFeature : public RenderFeature
    {
        SurfelGIFeature()           = default;
        ~SurfelGIFeature() override = default;

        StringView get_name() const override { return "SurfelGI"; }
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

        SurfelGIPassParams settings;

    private:
        SurfelGIPass     pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        bool             initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_SURFEL_GI_FEATURE_H
