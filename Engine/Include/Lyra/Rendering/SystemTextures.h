#pragma once

#ifndef LYRA_ENGINE_RENDERING_SYSTEM_TEXTURES_H
#define LYRA_ENGINE_RENDERING_SYSTEM_TEXTURES_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

namespace lyra
{
    struct AssetServer;
    /**
     * @brief centralized repository of built-in engine textures, fallback resources,
     * and procedural GPU-computed lookup tables (e.g. split-sum BRDF LUT, Rayleigh skymap).
     * Industry standard nomenclature: Unreal Engine (FSystemTextures), Frostbite (SystemTextures).
     */
    struct SystemTextures
    {
    public:
        SystemTextures() = default;
        ~SystemTextures();

        SystemTextures(const SystemTextures&)            = delete;
        SystemTextures& operator=(const SystemTextures&) = delete;

        SystemTextures(SystemTextures&&) noexcept            = default;
        SystemTextures& operator=(SystemTextures&&) noexcept = default;

        /**
         * @brief initialize default GPU fallback textures and compute procedural textures via GPU compute shaders.
         */
        bool init(GPUDevice device, Compiler compiler = {}, AssetServer* ams = nullptr);

        /**
         * @brief waits for GPU device idle and safely releases all system textures and views.
         */
        void shutdown();

        // standard fallback textures
        GPUTextureHandle get_white_texture() const;
        GPUTextureViewHandle get_white_view() const;

        GPUTextureHandle get_black_texture() const;
        GPUTextureViewHandle get_black_view() const;

        // normal & bump / height map fallbacks
        GPUTextureHandle get_normal_texture() const;
        GPUTextureViewHandle get_normal_view() const;
        GPUTextureHandle get_default_normal_texture() const { return get_normal_texture(); }
        GPUTextureViewHandle get_default_normal_view() const { return get_normal_view(); }

        GPUTextureHandle get_bump_texture() const;
        GPUTextureViewHandle get_bump_view() const;
        GPUTextureHandle get_default_bump_texture() const { return get_bump_texture(); }
        GPUTextureViewHandle get_default_bump_view() const { return get_bump_view(); }

        GPUTextureHandle get_default_pbr_texture() const;
        GPUTextureViewHandle get_default_pbr_view() const;

        // magenta / purple for unsupported or missing materials
        GPUTextureHandle get_magenta_texture() const;
        GPUTextureViewHandle get_magenta_view() const;
        GPUTextureHandle get_error_texture() const { return get_magenta_texture(); }
        GPUTextureViewHandle get_error_view() const { return get_magenta_view(); }

        // low-contrast subtle checkerboard for placeholder textures
        GPUTextureHandle get_checkerboard_texture() const;
        GPUTextureViewHandle get_checkerboard_view() const;

        // procedural Rayleigh-scattering atmospheric skymap (pure sky gradient without sun disc or clouds)
        GPUTextureHandle get_skymap_texture() const;
        GPUTextureViewHandle get_skymap_view() const;

        // precomputed environment BRDF split-sum LUT
        GPUTextureHandle get_brdf_lut_texture() const;
        GPUTextureViewHandle get_brdf_lut_view() const;

        // default environment cubemap fallback
        GPUTextureHandle get_environment_cubemap_texture() const;
        GPUTextureViewHandle get_environment_cubemap_view() const;

        // precomputed IES photometric light profiles atlas (256x16)
        GPUTextureHandle get_ies_atlas_texture() const;
        GPUTextureViewHandle get_ies_atlas_view() const;

        // blue noise for dithering & ray tracing
        GPUTextureHandle get_blue_noise_texture() const;
        GPUTextureViewHandle get_blue_noise_view() const;

    private:
        void init_solid_textures(GPUDevice device);
        void init_procedural_textures(GPUDevice device, Compiler compiler, AssetServer* ams);

        GPUDevice device;

        GPUTexture     white_texture;
        GPUTextureView white_view;

        GPUTexture     black_texture;
        GPUTextureView black_view;

        GPUTexture     normal_texture;
        GPUTextureView normal_view;

        GPUTexture     bump_texture;
        GPUTextureView bump_view;

        GPUTexture     default_pbr_texture;
        GPUTextureView default_pbr_view;

        GPUTexture     magenta_texture;
        GPUTextureView magenta_view;

        GPUTexture     checkerboard_texture;
        GPUTextureView checkerboard_view;

        GPUTexture     skymap_texture;
        GPUTextureView skymap_view;

        GPUTexture     brdf_lut_texture;
        GPUTextureView brdf_lut_view;

        GPUTexture     environment_cubemap_texture;
        GPUTextureView environment_cubemap_view;

        GPUTexture     ies_atlas_texture;
        GPUTextureView ies_atlas_view;

        GPUTexture     blue_noise_texture;
        GPUTextureView blue_noise_view;

        bool initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SYSTEM_TEXTURES_H
