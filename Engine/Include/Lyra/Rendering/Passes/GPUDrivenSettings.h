#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_SETTINGS_H
#define LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_SETTINGS_H

#include <Lyra/Rendering/Passes/TAAPass.h>
#include <Lyra/UISystem/Widgets/UIIcons.h>
#include <Lyra/Rendering/RendererSettings.h>
#include <Lyra/UISystem/Widgets/UIProperty.h>

#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{

    /**
     * @brief Dedicated configuration schema for GPU-Driven geometry pipeline & Hi-Z culling.
     */
    struct GPUDrivenSettings
    {
        // GPU Culling
        bool enable_hiz_culling     = true;
        bool enable_frustum_culling = true;
        bool enable_cone_culling    = true;
        bool enable_two_phase_cull  = true;

        // Meshlets & Buffers
        uint max_instances         = 65536;
        uint max_meshlets          = 262144;
        uint max_mesh_task_batches = 1024;
        uint max_draw_batches      = 65536;
        uint hiz_mip_levels        = 8;

        // Background & Post-Processing
        bool                enable_wireframe = false;
        TAASettings         taa{.enabled = false};
        BackgroundSettings  background;
        TonemappingSettings tonemapping;

        void draw_inspector()
        {
            ui::section("GPU Culling & Hi-Z", LYRA_ICON_DEBUG, [&]() {
                ui::properties([&]() {
                    ui::toggle("Hi-Z Occlusion Culling", enable_hiz_culling);
                    ui::toggle("Frustum Culling", enable_frustum_culling);
                    ui::toggle("Cone (Backface) Culling", enable_cone_culling);
                    ui::toggle("Two-Phase Culling", enable_two_phase_cull);
                    ui::integer("Hi-Z Mip Levels", (int&)hiz_mip_levels, 1, 1, 16);
                    ui::integer("Max Instances", (int&)max_instances, 1024, 1024, 1048576);
                    ui::integer("Max Meshlets", (int&)max_meshlets, 4096, 4096, 4194304);
                    ui::integer("Max Draw Batches", (int&)max_draw_batches, 1024, 1024, 262144);
                });
            });

            background.inspect();
            tonemapping.inspect();

            ui::section("Display", LYRA_ICON_CAMERA, [&]() {
                ui::properties([&]() {
                    ui::toggle("Wireframe Mode", enable_wireframe);
                    ui::toggle("Temporal Anti-Aliasing (TAA)", taa.enabled);
                });
            });
        }

        TOML to_toml() const
        {
            TOML tbl;
            tbl.insert("enable_hiz_culling", enable_hiz_culling);
            tbl.insert("enable_frustum_culling", enable_frustum_culling);
            tbl.insert("enable_cone_culling", enable_cone_culling);
            tbl.insert("enable_two_phase_cull", enable_two_phase_cull);
            tbl.insert("max_instances", static_cast<int64_t>(max_instances));
            tbl.insert("max_meshlets", static_cast<int64_t>(max_meshlets));
            tbl.insert("max_mesh_task_batches", static_cast<int64_t>(max_mesh_task_batches));
            tbl.insert("max_draw_batches", static_cast<int64_t>(max_draw_batches));
            tbl.insert("hiz_mip_levels", static_cast<int64_t>(hiz_mip_levels));
            tbl.insert("enable_wireframe", enable_wireframe);
            tbl.insert("background", background.serialize());
            tonemapping.serialize(tbl);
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
            if (auto val = tbl["enable_hiz_culling"].value<bool>()) enable_hiz_culling = *val;
            if (auto val = tbl["enable_frustum_culling"].value<bool>()) enable_frustum_culling = *val;
            if (auto val = tbl["enable_cone_culling"].value<bool>()) enable_cone_culling = *val;
            if (auto val = tbl["enable_two_phase_cull"].value<bool>()) enable_two_phase_cull = *val;
            if (auto val = tbl["max_instances"].value<int64_t>()) max_instances = static_cast<uint>(*val);
            if (auto val = tbl["max_meshlets"].value<int64_t>()) max_meshlets = static_cast<uint>(*val);
            if (auto val = tbl["max_mesh_task_batches"].value<int64_t>()) max_mesh_task_batches = static_cast<uint>(*val);
            if (auto val = tbl["max_draw_batches"].value<int64_t>()) max_draw_batches = static_cast<uint>(*val);
            if (auto val = tbl["hiz_mip_levels"].value<int64_t>()) hiz_mip_levels = static_cast<uint>(*val);
            if (auto val = tbl["enable_wireframe"].value<bool>()) enable_wireframe = *val;
            background.deserialize(tbl);
            tonemapping.deserialize(tbl);
        }

        static GPUDrivenSettings deserialize_toml(StringView toml_text)
        {
            GPUDrivenSettings s;
            try {
                auto parsed = toml::parse(toml_text);
                s.from_toml(parsed);
            } catch (...) {
            }
            return s;
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_SETTINGS_H
