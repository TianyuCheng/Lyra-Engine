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
     * Hooks RenderEvent::POST_PROCESS and composites bloom into SceneTargets::color.
     */
    struct BloomFeature : public RenderFeature
    {
        BloomFeature()           = default;
        ~BloomFeature() override = default;

        auto get_name() const -> StringView override { return "Bloom"; }
        int  priority(RenderEvent event) const override { return 0; }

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

        BloomSettings settings;

    private:
        BloomPass pass;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_BLOOM_FEATURE_H
