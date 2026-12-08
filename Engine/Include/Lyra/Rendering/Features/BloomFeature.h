#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_BLOOM_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_BLOOM_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/BloomPass.h>

namespace lyra
{
    /**
     * @brief Pluggable dual-filtering threshold bloom feature.
     *
     * Hooks RenderEvent::POST_PROCESS and publishes BloomTarget into frame_data.
     */
    struct BloomFeature : public RenderFeature
    {
        BloomFeature()           = default;
        ~BloomFeature() override = default;

        StringView get_name() const override { return "Bloom"; }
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
         * @brief FrameGraph hook invoked at RenderEvent::POST_PROCESS.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        BloomSettings settings;

    private:
        BloomPass pass;
        bool      initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_BLOOM_FEATURE_H
