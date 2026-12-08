#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/DepthOfFieldPass.h>

namespace lyra
{
    /**
     * @brief Pluggable physical depth-of-field bokeh blur feature.
     *
     * Hooks RenderEvent::POST_PROCESS and updates SceneTargets::color.
     */
    struct DepthOfFieldFeature : public RenderFeature
    {
        DepthOfFieldFeature()           = default;
        ~DepthOfFieldFeature() override = default;

        StringView get_name() const override { return "DepthOfField"; }
        int priority(RenderEvent event) const override { return 50; }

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
         * @brief FrameGraph hook invoked at RenderEvent::POST_PROCESS.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        DOFSettings settings;

    private:
        DepthOfFieldPass pass;
        bool             initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_DEPTH_OF_FIELD_FEATURE_H
