#pragma once

#ifndef LYRA_ENGINE_RENDERING_FEATURES_EDITOR_GRID_FEATURE_H
#define LYRA_ENGINE_RENDERING_FEATURES_EDITOR_GRID_FEATURE_H

#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/EditorGridPass.h>

namespace lyra
{
    /**
     * @brief Pluggable infinite editor grid overlay feature.
     *
     * Hooks RenderEvent::OVERLAY and renders depth-tested grid lines onto SceneTargets::color.
     */
    struct EditorGridFeature : public RenderFeature
    {
        EditorGridFeature()           = default;
        ~EditorGridFeature() override = default;

        auto get_name() const -> StringView override { return "EditorGrid"; }
        int  priority(RenderEvent event) const override { return 0; }

        void bind(RenderFeatureSet& features) override;
        bool init(const RenderInitContext& ctx) override;
        void shutdown() override;

        void inspect() override;
        bool configure(const TOML& config) override;
        TOML serialize() const override;

        /**
         * @brief FrameGraph hook invoked at RenderEvent::OVERLAY.
         */
        void execute(const RenderFrameContext& ctx);

        EditorGridSettings settings;

    private:
        EditorGridPass    pass;
        RenderInitContext init_ctx{};
        GPUTextureFormat  cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat  cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_EDITOR_GRID_FEATURE_H
