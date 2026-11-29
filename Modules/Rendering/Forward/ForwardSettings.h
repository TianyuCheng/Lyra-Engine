#pragma once

#ifndef LYRA_MODULES_RENDERING_FORWARD_FORWARD_SETTINGS_H
#define LYRA_MODULES_RENDERING_FORWARD_FORWARD_SETTINGS_H

#include <sstream>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

using namespace lyra;

/**
 * @brief Dedicated configuration schema for Forward and Forward+ rendering.
 */
struct ForwardSettings
    {
        // Cluster Lighting
        uint max_lights_per_cluster = 256;
        uint cluster_slices_z       = 24;

        // Shadows
        bool  enable_shadows        = true;
        uint  shadow_map_resolution = 2048;
        float shadow_bias           = 0.005f;

        // Rasterization / Depth
        bool enable_depth_prepass = true;
        bool enable_wireframe     = false;

        // Post-Processing
        float exposure        = 1.0f;
        bool  enable_bloom    = true;
        float bloom_threshold = 1.0f;

        // Debug visualization
        uint debug_mode = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = wireframe, 4 = heatmaps

        auto draw_inspector() -> void
        {
            ui::section("Forward+ Cluster", LYRA_ICON_LIGHT, [&]() {
                ui::properties([&]() {
                    ui::integer("Max Lights / Cluster", (int&)max_lights_per_cluster, 16, 16, 1024);
                    ui::integer("Cluster Slices Z", (int&)cluster_slices_z, 1, 4, 64);
                });
            });

            ui::section("Shadows", LYRA_ICON_LIGHT, [&]() {
                ui::properties([&]() {
                    ui::toggle("Enable Shadows", enable_shadows);
                    ui::integer("Shadow Map Resolution", (int&)shadow_map_resolution, 512, 512, 8192);
                    ui::number("Shadow Bias", shadow_bias, {.speed = 0.001f, .min = 0.0f, .max = 0.1f});
                });
            });

            ui::section("Rasterization", LYRA_ICON_NODE, [&]() {
                ui::properties([&]() {
                    ui::toggle("Depth Prepass", enable_depth_prepass);
                    ui::toggle("Wireframe", enable_wireframe);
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
            tbl.insert("max_lights_per_cluster", static_cast<int64_t>(max_lights_per_cluster));
            tbl.insert("cluster_slices_z", static_cast<int64_t>(cluster_slices_z));
            tbl.insert("enable_shadows", enable_shadows);
            tbl.insert("shadow_map_resolution", static_cast<int64_t>(shadow_map_resolution));
            tbl.insert("shadow_bias", static_cast<double>(shadow_bias));
            tbl.insert("enable_depth_prepass", enable_depth_prepass);
            tbl.insert("enable_wireframe", enable_wireframe);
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
            if (auto val = tbl["max_lights_per_cluster"].value<int64_t>()) max_lights_per_cluster = static_cast<uint>(*val);
            if (auto val = tbl["cluster_slices_z"].value<int64_t>()) cluster_slices_z = static_cast<uint>(*val);
            if (auto val = tbl["enable_shadows"].value<bool>()) enable_shadows = *val;
            if (auto val = tbl["shadow_map_resolution"].value<int64_t>()) shadow_map_resolution = static_cast<uint>(*val);
            if (auto val = tbl["shadow_bias"].value<double>()) shadow_bias = static_cast<float>(*val);
            if (auto val = tbl["enable_depth_prepass"].value<bool>()) enable_depth_prepass = *val;
            if (auto val = tbl["enable_wireframe"].value<bool>()) enable_wireframe = *val;
            if (auto val = tbl["exposure"].value<double>()) exposure = static_cast<float>(*val);
            if (auto val = tbl["enable_bloom"].value<bool>()) enable_bloom = *val;
            if (auto val = tbl["bloom_threshold"].value<double>()) bloom_threshold = static_cast<float>(*val);
            if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
        }

        static auto deserialize_toml(StringView toml_text) -> ForwardSettings
        {
            ForwardSettings s;
            try {
                auto parsed = toml::parse(toml_text);
                s.from_toml(parsed);
            } catch (...) {
            }
            return s;
        }
    };

#endif // LYRA_MODULES_RENDERING_FORWARD_FORWARD_SETTINGS_H
