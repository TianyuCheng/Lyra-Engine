#pragma once

#ifndef LYRA_MODULES_RENDERING_FORWARD_FORWARD_SETTINGS_H
#define LYRA_MODULES_RENDERING_FORWARD_FORWARD_SETTINGS_H

#include <Lyra/UISystem/Widgets/UIIcons.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

#include <Lyra/Rendering/Passes/TAAPass.h>
#include <Lyra/Rendering/RendererSettings.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>

#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

using namespace lyra;

/**
 * @brief Dedicated configuration schema for Forward and Forward+ rendering.
 */
struct ForwardSettings
{
    // Execution Strategy
    bool use_gpu_driven = false;

    // Cluster Lighting
    uint max_lights_per_cluster = 256;
    uint cluster_slices_z       = 24;

    // Shadows
    ShadowMapSettings shadow;

    // Rasterization / Depth
    bool enable_depth_prepass = true;
    bool enable_wireframe     = false;

    // Background & Post-Processing
    BackgroundSettings  background;
    TonemappingSettings tonemapping;
    TAASettings         taa{.enabled = false};

    // Debug visualization
    uint debug_mode = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = wireframe, 4 = heatmaps

    void draw_inspector()
    {
        ui::section("Execution Strategy", LYRA_ICON_SETTINGS, [&]() {
            ui::properties([&]() {
                ui::toggle("GPU-Driven Opaque", use_gpu_driven);
            });
        });

        ui::section("Forward+ Cluster", LYRA_ICON_LIGHT, [&]() {
            ui::properties([&]() {
                ui::integer("Max Lights / Cluster", (int&)max_lights_per_cluster, 16, 16, 1024);
                ui::integer("Cluster Slices Z", (int&)cluster_slices_z, 1, 4, 64);
            });
        });

        ui::section("Shadows", LYRA_ICON_LIGHT, [&]() {
            ui::properties([&]() {
                ui::toggle("Enable Shadows", shadow.enabled);
                ui::integer("Shadow Map Resolution", (int&)shadow.resolution, 512, 512, 8192);
                ui::number("Shadow Bias", shadow.bias, {.speed = 0.001f, .min = 0.0f, .max = 0.1f});
            });
        });

        ui::section("Rasterization", LYRA_ICON_NODE, [&]() {
            ui::properties([&]() {
                ui::toggle("Depth Prepass", enable_depth_prepass);
                ui::toggle("Wireframe", enable_wireframe);
            });
        });

        background.inspect();
        tonemapping.inspect();
    }

    TOML to_toml() const
    {
        TOML tbl;
        tbl.insert("use_gpu_driven", use_gpu_driven);
        tbl.insert("max_lights_per_cluster", static_cast<int64_t>(max_lights_per_cluster));
        tbl.insert("cluster_slices_z", static_cast<int64_t>(cluster_slices_z));
        tbl.insert("enable_shadows", shadow.enabled);
        tbl.insert("shadow_map_resolution", static_cast<int64_t>(shadow.resolution));
        tbl.insert("shadow_bias", static_cast<double>(shadow.bias));
        tbl.insert("enable_depth_prepass", enable_depth_prepass);
        tbl.insert("enable_wireframe", enable_wireframe);
        tbl.insert("background", background.serialize());
        tonemapping.serialize(tbl);
        tbl.insert("debug_mode", static_cast<int64_t>(debug_mode));
        return tbl;
    }

    String serialize_toml() const
    {
        std::stringstream ss;
        ss << to_toml() << "\n";
        return ss.str();
    }

    void from_toml(const TOML& tbl)
    {
        if (auto val = tbl["use_gpu_driven"].value<bool>()) use_gpu_driven = *val;
        if (auto val = tbl["max_lights_per_cluster"].value<int64_t>()) max_lights_per_cluster = static_cast<uint>(*val);
        if (auto val = tbl["cluster_slices_z"].value<int64_t>()) cluster_slices_z = static_cast<uint>(*val);
        if (auto val = tbl["enable_shadows"].value<bool>()) shadow.enabled = *val;
        if (auto val = tbl["shadow_map_resolution"].value<int64_t>()) shadow.resolution = static_cast<uint>(*val);
        if (auto val = tbl["shadow_bias"].value<double>()) shadow.bias = static_cast<float>(*val);
        if (auto val = tbl["enable_depth_prepass"].value<bool>()) enable_depth_prepass = *val;
        if (auto val = tbl["enable_wireframe"].value<bool>()) enable_wireframe = *val;
        background.deserialize(tbl);
        tonemapping.deserialize(tbl);
        if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
    }

    static ForwardSettings deserialize_toml(StringView toml_text)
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
