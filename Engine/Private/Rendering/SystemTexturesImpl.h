#pragma once

#ifndef LYRA_PRIVATE_RENDERING_SYSTEM_TEXTURES_IMPL_H
#define LYRA_PRIVATE_RENDERING_SYSTEM_TEXTURES_IMPL_H

#include <Lyra/Rendering/SystemTextures.h>

namespace lyra
{
    struct SystemTextures::Impl
    {
        ~Impl()
        {
            shutdown();
        }

        bool init(GPUDevice device, Compiler compiler, AssetServer* ams);
        void shutdown();
        void init_solid_textures(GPUDevice device);
        void init_procedural_textures(GPUDevice device, Compiler compiler, AssetServer* ams);

        bool dispatch_compute_lut(
            GPUDevice      device,
            Compiler       compiler,
            CString        module_name,
            CString        shader_path,
            GPUTexture     texture,
            GPUTextureView view,
            uint           width,
            uint           height,
            uint           group_size_x,
            uint           group_size_y);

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

#endif // LYRA_PRIVATE_RENDERING_SYSTEM_TEXTURES_IMPL_H
