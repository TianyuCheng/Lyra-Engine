#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_FEATURE_H
#define LYRA_ENGINE_RENDERING_RENDER_FEATURE_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Rendering/RenderEvent.h>

namespace lyra
{
    struct RendererManager;

    /**
     * @brief Base interface for pluggable, cross-renderer rendering features.
     *
     * Features compose one or more low-level passes, own their settings/UI/serialization,
     * and bind callbacks to RenderEvent hook points on RendererManager.
     */
    struct RenderFeature
    {
        virtual ~RenderFeature() = default;

        /**
         * @brief Unique human-readable name used for UI, logging, and TOML [features.<name>] sections.
         */
        virtual auto get_name() const -> StringView = 0;

        /**
         * @brief Execution priority within a RenderEvent (lower runs first, registration order breaks ties).
         */
        virtual int priority(RenderEvent event) const { return 0; }

        /**
         * @brief Bind feature callbacks to RenderEvent hook points on RendererManager.
         */
        virtual auto bind(RendererManager& manager) -> void = 0;

        /**
         * @brief Initialize GPU resources and pipelines for this feature.
         */
        virtual bool init(GPUDevice device, Compiler compiler) { return true; }

        /**
         * @brief Release all owned GPU resources.
         */
        virtual void shutdown() {}

        /**
         * @brief Handle viewport resize.
         */
        virtual void resize(uint width, uint height) {}

        /**
         * @brief Draw ImGui inspector controls for this feature.
         */
        virtual void inspect() {}

        /**
         * @brief Apply TOML configuration settings.
         */
        virtual bool configure(const TOML& config) { return true; }

        /**
         * @brief Serialize current settings to a TOML table.
         */
        virtual TOML serialize() const { return TOML{}; }

        bool enabled = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_FEATURE_H
