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

        StringView get_name() const override { return "EditorGrid"; }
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
         * @brief FrameGraph hook invoked at RenderEvent::OVERLAY.
         */
        auto execute(const RenderFrameContext& ctx) -> void;

        EditorGridSettings settings;

    private:
        EditorGridPass   pass;
        GPUDevice        device;
        Compiler         compiler;
        ShaderCache*     shader_cache        = nullptr;
        FileLoader*      file_loader         = nullptr;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
        bool             initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FEATURES_EDITOR_GRID_FEATURE_H
