#pragma once

#ifndef LYRA_MODULES_RENDERING_PATHTRACER_PATHTRACER_SETTINGS_H
#define LYRA_MODULES_RENDERING_PATHTRACER_PATHTRACER_SETTINGS_H

#include <sstream>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>

using namespace lyra;

/**
 * @brief Dedicated configuration schema for Hardware / Compute Path Tracer.
 */
struct PathTracerSettings
    {
        // Path Tracing Sampling
        uint  max_bounces           = 4;
        uint  samples_per_pixel     = 1;
        uint  rr_min_depth          = 3;
        float rr_threshold          = 0.1f;
        bool  enable_vndf_sampling  = true;

        // À-Trous Wavelet Denoiser
        bool  enable_denoiser       = false;
        uint  denoiser_iterations   = 4;
        float denoiser_sigma_luma   = 4.0f;
        float denoiser_sigma_normal = 32.0f;
        float denoiser_sigma_depth  = 1.0f;

        // Display
        float exposure              = 1.0f;
        uint  debug_mode            = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = heatmaps

        auto draw_inspector() -> void
        {
            ui::section("Path Tracing Integrator", LYRA_ICON_CAMERA, [&]() {
                ui::properties([&]() {
                    ui::integer("Max Bounces", (int&)max_bounces, 1, 1, 32);
                    ui::integer("Samples Per Pixel (SPP)", (int&)samples_per_pixel, 1, 1, 64);
                    ui::integer("Russian Roulette Min Depth", (int&)rr_min_depth, 1, 1, 16);
                    ui::number("Russian Roulette Threshold", rr_threshold, {.speed = 0.01f, .min = 0.01f, .max = 1.0f});
                    ui::toggle("VNDF Importance Sampling", enable_vndf_sampling);
                });
            });

            ui::section("À-Trous Denoiser", LYRA_ICON_SETTINGS, [&]() {
                ui::properties([&]() {
                    ui::toggle("Enable Denoiser", enable_denoiser);
                    ui::integer("Iterations", (int&)denoiser_iterations, 1, 1, 8);
                    ui::number("Sigma Luma", denoiser_sigma_luma, {.speed = 0.1f, .min = 0.1f, .max = 20.0f});
                    ui::number("Sigma Normal", denoiser_sigma_normal, {.speed = 1.0f, .min = 1.0f, .max = 128.0f});
                    ui::number("Sigma Depth", denoiser_sigma_depth, {.speed = 0.05f, .min = 0.01f, .max = 5.0f});
                });
            });

            ui::section("Display", LYRA_ICON_CAMERA, [&]() {
                ui::properties([&]() {
                    ui::number("Exposure", exposure, {.speed = 0.05f, .min = 0.01f, .max = 10.0f});
                });
            });
        }

        auto to_toml() const -> TOML
        {
            TOML tbl;
            tbl.insert("max_bounces", static_cast<int64_t>(max_bounces));
            tbl.insert("samples_per_pixel", static_cast<int64_t>(samples_per_pixel));
            tbl.insert("rr_min_depth", static_cast<int64_t>(rr_min_depth));
            tbl.insert("rr_threshold", static_cast<double>(rr_threshold));
            tbl.insert("enable_vndf_sampling", enable_vndf_sampling);
            tbl.insert("enable_denoiser", enable_denoiser);
            tbl.insert("denoiser_iterations", static_cast<int64_t>(denoiser_iterations));
            tbl.insert("denoiser_sigma_luma", static_cast<double>(denoiser_sigma_luma));
            tbl.insert("denoiser_sigma_normal", static_cast<double>(denoiser_sigma_normal));
            tbl.insert("denoiser_sigma_depth", static_cast<double>(denoiser_sigma_depth));
            tbl.insert("exposure", static_cast<double>(exposure));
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
            if (auto val = tbl["max_bounces"].value<int64_t>()) max_bounces = static_cast<uint>(*val);
            if (auto val = tbl["samples_per_pixel"].value<int64_t>()) samples_per_pixel = static_cast<uint>(*val);
            if (auto val = tbl["rr_min_depth"].value<int64_t>()) rr_min_depth = static_cast<uint>(*val);
            if (auto val = tbl["rr_threshold"].value<double>()) rr_threshold = static_cast<float>(*val);
            if (auto val = tbl["enable_vndf_sampling"].value<bool>()) enable_vndf_sampling = *val;
            if (auto val = tbl["enable_denoiser"].value<bool>()) enable_denoiser = *val;
            if (auto val = tbl["denoiser_iterations"].value<int64_t>()) denoiser_iterations = static_cast<uint>(*val);
            if (auto val = tbl["denoiser_sigma_luma"].value<double>()) denoiser_sigma_luma = static_cast<float>(*val);
            if (auto val = tbl["denoiser_sigma_normal"].value<double>()) denoiser_sigma_normal = static_cast<float>(*val);
            if (auto val = tbl["denoiser_sigma_depth"].value<double>()) denoiser_sigma_depth = static_cast<float>(*val);
            if (auto val = tbl["exposure"].value<double>()) exposure = static_cast<float>(*val);
            if (auto val = tbl["debug_mode"].value<int64_t>()) debug_mode = static_cast<uint>(*val);
        }

        static auto deserialize_toml(StringView toml_text) -> PathTracerSettings
        {
            PathTracerSettings s;
            try {
                auto parsed = toml::parse(toml_text);
                s.from_toml(parsed);
            } catch (...) {
            }
            return s;
        }
    };

#endif // LYRA_MODULES_RENDERING_PATHTRACER_PATHTRACER_SETTINGS_H
