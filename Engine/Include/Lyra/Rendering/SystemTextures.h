#pragma once

#ifndef LYRA_ENGINE_RENDERING_SYSTEM_TEXTURES_H
#define LYRA_ENGINE_RENDERING_SYSTEM_TEXTURES_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

namespace lyra
{
    struct AssetServer;
    struct ShaderCache;
    struct FileLoader;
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
        bool init(GPUDevice device, Compiler compiler = {}, AssetServer* ams = nullptr,
            ShaderCache* cache = nullptr, FileLoader* loader = nullptr);

        /**
         * @brief waits for GPU device idle and safely releases all system textures and views.
         */
        void shutdown();

        // standard fallback textures
        auto get_white_texture() const -> GPUTextureHandle;
        auto get_white_view() const -> GPUTextureViewHandle;

        auto get_black_texture() const -> GPUTextureHandle;
        auto get_black_view() const -> GPUTextureViewHandle;

        // normal & bump / height map fallbacks
        auto                 get_normal_texture() const -> GPUTextureHandle;
        auto                 get_normal_view() const -> GPUTextureViewHandle;
        GPUTextureHandle     get_default_normal_texture() const { return get_normal_texture(); }
        GPUTextureViewHandle get_default_normal_view() const { return get_normal_view(); }

        auto                 get_bump_texture() const -> GPUTextureHandle;
        auto                 get_bump_view() const -> GPUTextureViewHandle;
        GPUTextureHandle     get_default_bump_texture() const { return get_bump_texture(); }
        GPUTextureViewHandle get_default_bump_view() const { return get_bump_view(); }

        auto get_default_pbr_texture() const -> GPUTextureHandle;
        auto get_default_pbr_view() const -> GPUTextureViewHandle;

        // magenta / purple for unsupported or missing materials
        auto                 get_magenta_texture() const -> GPUTextureHandle;
        auto                 get_magenta_view() const -> GPUTextureViewHandle;
        GPUTextureHandle     get_error_texture() const { return get_magenta_texture(); }
        GPUTextureViewHandle get_error_view() const { return get_magenta_view(); }

        // low-contrast subtle checkerboard for placeholder textures
        auto get_checkerboard_texture() const -> GPUTextureHandle;
        auto get_checkerboard_view() const -> GPUTextureViewHandle;

        // procedural Rayleigh-scattering atmospheric skymap (pure sky gradient without sun disc or clouds)
        auto get_skymap_texture() const -> GPUTextureHandle;
        auto get_skymap_view() const -> GPUTextureViewHandle;

        // precomputed environment BRDF split-sum LUT
        auto get_brdf_lut_texture() const -> GPUTextureHandle;
        auto get_brdf_lut_view() const -> GPUTextureViewHandle;

        // default environment cubemap fallback
        auto get_environment_cubemap_texture() const -> GPUTextureHandle;
        auto get_environment_cubemap_view() const -> GPUTextureViewHandle;

        // precomputed IES photometric light profiles atlas (256x16)
        auto get_ies_atlas_texture() const -> GPUTextureHandle;
        auto get_ies_atlas_view() const -> GPUTextureViewHandle;

        // blue noise for dithering & ray tracing
        auto get_blue_noise_texture() const -> GPUTextureHandle;
        auto get_blue_noise_view() const -> GPUTextureViewHandle;

    private:
        void init_solid_textures(GPUDevice device);
        void init_procedural_textures(GPUDevice device, Compiler compiler, ShaderCache* cache, FileLoader* loader);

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
