#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/TAAPass.h>
#include <Lyra/Rendering/Passes/MotionVectorPass.h>

namespace lyra
{
    /**
     * @brief Pluggable Temporal Anti-Aliasing feature composing MotionVectorPass and TAAPass.
     *
     * Hooks RenderEvent::UPSCALE. If the active renderer already published a MotionVectorTarget
     * into frame_data (e.g., GPUDriven visibility motion vectors), it reuses that buffer;
     * otherwise it generates screen-space motion vectors via MotionVectorPass.
     */
    struct TAAFeature : public RenderFeature
    {
        TAAFeature()           = default;
        ~TAAFeature() override = default;

        StringView get_name() const override { return "TAA"; }
        int priority(RenderEvent event) const override { return 0; }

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
         * @brief FrameGraph hook invoked at RenderEvent::UPSCALE.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        TAASettings settings;

    private:
        MotionVectorPass motion_vector_pass;
        TAAPass          taa_pass;
        GPUDevice        device;
        Compiler         compiler;
        bool             initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_TAA_FEATURE_H
