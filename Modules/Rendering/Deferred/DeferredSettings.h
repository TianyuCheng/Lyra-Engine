#pragma once

#ifndef LYRA_MODULES_RENDERING_DEFERRED_DEFERRED_SETTINGS_H
#define LYRA_MODULES_RENDERING_DEFERRED_DEFERRED_SETTINGS_H

#include <sstream>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

using namespace lyra;

/**
 * @brief Dedicated configuration schema for Deferred G-Buffer and lighting.
 */
struct DeferredSettings
    {
        // Cascaded Shadow Maps
        bool  enable_shadows   = true;
        float csm_split_lambda = 0.85f;
        uint  pcf_samples      = 16;
        float pcf_radius       = 0.002f;

        // Image-Based Lighting
        bool enable_ibl          = true;
        uint ibl_specular_samples = 32;

        // Screen Space Reflections
        bool enable_ssr   = true;
        uint ssr_max_step = 64;

        // Post-Processing
        float exposure        = 1.0f;
        bool  enable_bloom    = true;
        float bloom_threshold = 1.0f;

        // Debug visualization
        uint debug_mode = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = roughness, 4 = metallic

        auto draw_inspector() -> void
        {
            ui::section("Shadow Filtering", LYRA_ICON_LIGHT, [&]() {
                ui::properties([&]() {
                    ui::toggle("Enable Shadows", enable_shadows);
                    ui::number("CSM Split Lambda", csm_split_lambda, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
                    ui::integer("PCF Samples", (int&)pcf_samples, 2, 4, 64);
                    ui::number("PCF Radius", pcf_radius, {.speed = 0.0005f, .min = 0.0f, .max = 0.05f});
                });
            });

            ui::section("Reflections & IBL", LYRA_ICON_CAMERA, [&]() {
                ui::properties([&]() {
                    ui::toggle("Enable IBL", enable_ibl);
                    ui::integer("IBL Specular Samples", (int&)ibl_specular_samples, 4, 8, 128);
                    ui::toggle("Enable SSR", enable_ssr);
                    ui::integer("SSR Max Steps", (int&)ssr_max_step, 8, 16, 256);
                });
            });

            ui::section("Post Processing", LYRA_ICON_CAMERA, [&]() {
                ui::properties([&]() {
                    ui::number("Exposure", exposure, {.speed = 0.05f, .min = 0.01f, .max = 10.0f});
                    ui::toggle("Bloom", enable_bloom);
                    ui::number("Bloom Threshold", bloom_threshold, {.speed = 0.05f, .min = 0.0f, .max = 10.0f});
                });
            });
        }

        auto to_toml() const -> TOML
        {
            TOML tbl;
            tbl.insert("enable_shadows", enable_shadows);
            tbl.insert("csm_split_lambda", static_cast<double>(csm_split_lambda));
            tbl.insert("pcf_samples", static_cast<int64_t>(pcf_samples));
            tbl.insert("pcf_radius", static_cast<double>(pcf_radius));
            tbl.insert("enable_ibl", enable_ibl);
            tbl.insert("ibl_specular_samples", static_cast<int64_t>(ibl_specular_samples));
            tbl.insert("enable_ssr", enable_ssr);
            tbl.insert("ssr_max_step", static_cast<int64_t>(ssr_max_step));
            tbl.insert("exposure", static_cast<double>(exposure));
            tbl.insert("enable_bloom", enable_bloom);
            tbl.insert("bloom_threshold", static_cast<double>(bloom_threshold));
            tbl.insert("debug_mode", static_cast<int64_t>(debug_mode));
            return tbl;
        }

        auto serialize_toml() const -> String
        {
            std::stringstream ss;
            ss << to_toml() << "\n";
            return ss.str();
        }

        auto from_toml(const TOML& tbl) -> void
        {
            if (auto val = tbl["enable_shadows"].value<bool>()) enable_shadows = *val;
            if (auto val = tbl["csm_split_lambda"].value<double>()) csm_split_lambda = static_cast<float>(*val);
            if (auto val = tbl["pcf_samples"].value<int64_t>()) pcf_samples = static_cast<uint>(*val);
            if (auto val = tbl["pcf_radius"].value<double>()) pcf_radius = static_cast<float>(*val);
            if (auto val = tbl["enable_ibl"].value<bool>()) enable_ibl = *val;
            if (auto val = tbl["ibl_specular_samples"].value<int64_t>()) ibl_specular_samples = static_cast<uint>(*val);
            if (auto val = tbl["enable_ssr"].value<bool>()) enable_ssr = *val;
            if (auto val = tbl["ssr_max_step"].value<int64_t>()) ssr_max_step = static_cast<uint>(*val);
            if (auto val = tbl["exposure"].value<double>()) exposure = static_cast<float>(*val);
            if (auto val = tbl["enable_bloom"].value<bool>()) enable_bloom = *val;
            if (auto val = tbl["bloom_threshold"].value<double>()) bloom_threshold = static_cast<float>(*val);
            if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
        }

        static auto deserialize_toml(StringView toml_text) -> DeferredSettings
        {
            DeferredSettings s;
            try {
                auto parsed = toml::parse(toml_text);
                s.from_toml(parsed);
            } catch (...) {
            }
            return s;
        }
    };

#endif // LYRA_MODULES_RENDERING_DEFERRED_DEFERRED_SETTINGS_H
