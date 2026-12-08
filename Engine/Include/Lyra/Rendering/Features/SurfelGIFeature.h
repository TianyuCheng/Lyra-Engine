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

        auto get_name() const -> StringView override { return "SurfelGI"; }
        auto priority(RenderEvent event) const -> int override { return -25; }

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
