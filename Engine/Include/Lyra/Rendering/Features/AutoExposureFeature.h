#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/AutoExposurePass.h>

namespace lyra
{
    /**
     * @brief Pluggable histogram auto-exposure and eye adaptation feature.
     *
     * Hooks RenderEvent::POST_PROCESS (early) and publishes AutoExposureTarget into frame_data.
     */
    struct AutoExposureFeature : public RenderFeature
    {
        AutoExposureFeature()           = default;
        ~AutoExposureFeature() override = default;

        StringView get_name() const override { return "AutoExposure"; }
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
         * @brief FrameGraph hook invoked at RenderEvent::POST_PROCESS.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        AutoExposureSettings settings;

    private:
        AutoExposurePass pass;
        bool             initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_AUTO_EXPOSURE_FEATURE_H
