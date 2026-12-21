#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_SETTINGS_H
#define LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_SETTINGS_H

#include <Lyra/Rendering/RendererSettings.h>

#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{

    /**
     * @brief Dedicated configuration schema for Hardware / Compute Path Tracer.
     */
    struct PathTracerSettings
    {
        // Path Tracing Sampling
        uint  max_bounces          = 4;
        uint  samples_per_pixel    = 1;
        uint  rr_min_depth         = 3;
        float rr_threshold         = 0.1f;
        bool  enable_vndf_sampling = true;
        bool  enable_mis           = true;

        // ReSTIR DI (Direct Illumination)
        bool  enable_restir_di          = false;
        uint  restir_initial_candidates = 8;
        uint  restir_temporal_max_m     = 20;
        uint  restir_spatial_neighbors  = 4;
        float restir_spatial_radius     = 16.0f;

        // ReSTIR GI (Global Illumination)
        bool  enable_restir_gi            = false;
        uint  restir_gi_temporal_max_m    = 16;
        uint  restir_gi_spatial_neighbors = 4;
        float restir_gi_spatial_radius    = 16.0f;

        // ReSTIR PT (Spatiotemporal Path Resampling - mutually exclusive with ReSTIR DI/GI)
        bool  enable_restir_pt              = false;
        uint  restir_pt_temporal_max_m      = 16;
        uint  restir_pt_spatial_neighbors   = 4;
        float restir_pt_spatial_radius      = 16.0f;
        float restir_pt_roughness_threshold = 0.25f;

        // World-Space Radiance Cache
        bool  enable_radiance_cache      = false;
        float radiance_cache_cell_size   = 0.25f;
        uint  radiance_cache_capacity    = 65536;
        uint  radiance_cache_min_samples = 4;
        uint  radiance_cache_max_samples = 64;
        uint  radiance_cache_max_age     = 120;

        // À-Trous Wavelet Denoiser
        bool  enable_denoiser       = false;
        uint  denoiser_iterations   = 4;
        float denoiser_sigma_luma   = 4.0f;
        float denoiser_sigma_normal = 32.0f;
        float denoiser_sigma_depth  = 1.0f;

        // Background & Post-Processing
        BackgroundSettings  background;
        TonemappingSettings tonemapping;
        uint                debug_mode = 0; // 0 = lit, 1 = normal, 2 = albedo, 3 = heatmaps

        void        draw_inspector();
        TOML        to_toml() const;
        String      serialize_toml() const;
        void        from_toml(const TOML& tbl);
        static auto deserialize_toml(StringView toml_text) -> PathTracerSettings;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_SETTINGS_H
