#pragma once

#ifndef LYRA_MODULES_RENDERING_DEFERRED_DEFERRED_SETTINGS_H
#define LYRA_MODULES_RENDERING_DEFERRED_DEFERRED_SETTINGS_H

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
 * @brief Dedicated configuration schema for Deferred G-Buffer and lighting.
 */
struct DeferredSettings
{
    // Execution Strategy
    bool use_gpu_driven = false;

    // Cascaded Shadow Maps
    ShadowMapSettings shadow;

    // Image-Based Lighting
    bool enable_ibl           = true;
    uint ibl_specular_samples = 32;

    // Screen Space Reflections
    bool enable_ssr   = true;
    uint ssr_max_step = 64;

    // Background & Post-Processing
    BackgroundSettings  background;
    TonemappingSettings tonemapping;
    TAASettings         taa{.enabled = false};

    // Debug visualization
    uint debug_mode = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = roughness, 4 = metallic

    void draw_inspector()
    {
        ui::section("Execution Strategy", LYRA_ICON_SETTINGS, [&]() {
            ui::properties([&]() {
                ui::toggle("GPU-Driven G-Buffer", use_gpu_driven);
            });
        });

        ui::section("Shadow Filtering", LYRA_ICON_LIGHT, [&]() {
            ui::properties([&]() {
                ui::toggle("Enable Shadows", shadow.enabled);
                ui::number("CSM Split Lambda", shadow.csm_split_lambda, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
                ui::integer("PCF Samples", (int&)shadow.pcf_samples, 2, 4, 64);
                ui::number("PCF Radius", shadow.pcf_radius, {.speed = 0.0005f, .min = 0.0f, .max = 0.05f});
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

        background.inspect();
        tonemapping.inspect();
    }

    TOML to_toml() const
    {
        TOML tbl;
        tbl.insert("use_gpu_driven", use_gpu_driven);
        tbl.insert("enable_shadows", shadow.enabled);
        tbl.insert("csm_split_lambda", static_cast<double>(shadow.csm_split_lambda));
        tbl.insert("pcf_samples", static_cast<int64_t>(shadow.pcf_samples));
        tbl.insert("pcf_radius", static_cast<double>(shadow.pcf_radius));
        tbl.insert("enable_ibl", enable_ibl);
        tbl.insert("ibl_specular_samples", static_cast<int64_t>(ibl_specular_samples));
        tbl.insert("enable_ssr", enable_ssr);
        tbl.insert("ssr_max_step", static_cast<int64_t>(ssr_max_step));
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
        if (auto val = tbl["enable_shadows"].value<bool>()) shadow.enabled = *val;
        if (auto val = tbl["csm_split_lambda"].value<double>()) shadow.csm_split_lambda = static_cast<float>(*val);
        if (auto val = tbl["pcf_samples"].value<int64_t>()) shadow.pcf_samples = static_cast<uint>(*val);
        if (auto val = tbl["pcf_radius"].value<double>()) shadow.pcf_radius = static_cast<float>(*val);
        if (auto val = tbl["enable_ibl"].value<bool>()) enable_ibl = *val;
        if (auto val = tbl["ibl_specular_samples"].value<int64_t>()) ibl_specular_samples = static_cast<uint>(*val);
        if (auto val = tbl["enable_ssr"].value<bool>()) enable_ssr = *val;
        if (auto val = tbl["ssr_max_step"].value<int64_t>()) ssr_max_step = static_cast<uint>(*val);
        background.deserialize(tbl);
        tonemapping.deserialize(tbl);
        if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
    }

    static DeferredSettings deserialize_toml(StringView toml_text)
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
