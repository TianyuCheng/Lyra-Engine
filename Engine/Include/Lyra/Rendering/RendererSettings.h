#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDERER_SETTINGS_H
#define LYRA_ENGINE_RENDERING_RENDERER_SETTINGS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{
    /**
     * @brief Selects how a renderer's background pass fills unoccluded pixels.
     */
    enum struct BackgroundMode : uint
    {
        SOLID_COLOR = 0,
        ATMOSPHERE  = 1,
        CUBEMAP     = 2,
    };

    /**
     * @brief Selects the HDR-to-LDR tone reproduction operator.
     */
    enum struct TonemapOperator : uint
    {
        ACES       = 0,
        REINHARD   = 1,
        AGX        = 2,
        UNCHARTED2 = 3,
        NONE       = 4,
    };

    /**
     * @brief Composable background pass configuration helper for renderers.
     */
    struct BackgroundSettings
    {
        BackgroundMode mode         = BackgroundMode::ATMOSPHERE;
        Vector4        clear_color  = Vector4(0.12f, 0.12f, 0.14f, 1.0f);
        float          sky_exposure = 1.0f;
        float          sky_rotation = 0.0f;

        /**
         * @brief Draw the Background inspector section and editable controls.
         */
        void inspect();

        /**
         * @brief Serialize settings into a new TOML table.
         */
        TOML serialize() const;

        /**
         * @brief Serialize settings into an existing TOML table.
         */
        void serialize(TOML& tbl) const;

        /**
         * @brief Deserialize settings from a TOML table (supporting both flat keys and [background] sub-table).
         */
        void deserialize(const TOML& tbl);

        /**
         * @brief Parse settings from a TOML string.
         */
        static BackgroundSettings from_toml(StringView toml_text);
    };

    /**
     * @brief Composable tonemapping and color grading configuration helper for renderers.
     */
    struct TonemappingSettings
    {
        float exposure          = 1.0f;
        uint  operator_type     = 0;     ///< 0 = ACES, 1 = Reinhard, 2 = AgX, 3 = Uncharted2, 4 = None
        float bloom_intensity   = 1.0f;  ///< bloom multiplier
        bool  use_auto_exposure = false; ///< whether to sample exposure from exposure_texture

        TonemapOperator get_operator() const
        {
            return operator_type <= static_cast<uint>(TonemapOperator::NONE)
                       ? static_cast<TonemapOperator>(operator_type)
                       : TonemapOperator::ACES;
        }

        void set_operator(TonemapOperator op)
        {
            operator_type = static_cast<uint>(op);
        }

        /**
         * @brief Draw the Tonemapping inspector section and editable controls.
         */
        void inspect();

        /**
         * @brief Serialize settings into a new TOML table.
         */
        TOML serialize() const;

        /**
         * @brief Serialize settings into an existing TOML table.
         */
        void serialize(TOML& tbl) const;

        /**
         * @brief Deserialize settings from a TOML table (supporting both flat keys and [tonemapping] sub-table).
         */
        void deserialize(const TOML& tbl);

        /**
         * @brief Parse settings from a TOML string.
         */
        static TonemappingSettings from_toml(StringView toml_text);
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDERER_SETTINGS_H
