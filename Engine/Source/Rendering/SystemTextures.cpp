#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHIEnums.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHIUtils.h>
#include <Lyra/Rendering/Geometry.h>
#include <Rendering/SystemTexturesImpl.h>
#include <Lyra/Rendering/SystemTextures.h>

using namespace lyra;

SystemTextures::SystemTextures()
    : impl(std::make_unique<Impl>())
{
}

SystemTextures::~SystemTextures() = default;

SystemTextures::SystemTextures(SystemTextures&&) noexcept = default;

SystemTextures& SystemTextures::operator=(SystemTextures&&) noexcept = default;

bool SystemTextures::init(GPUDevice device, Compiler compiler, AssetServer* ams)
{
    return impl->init(device, compiler, ams);
}

void SystemTextures::shutdown()
{
    if (impl) {
        impl->shutdown();
    }
}

GPUTextureHandle SystemTextures::get_white_texture() const
{
    return impl->white_texture;
}

GPUTextureViewHandle SystemTextures::get_white_view() const
{
    return impl->white_view;
}

GPUTextureHandle SystemTextures::get_black_texture() const
{
    return impl->black_texture;
}

GPUTextureViewHandle SystemTextures::get_black_view() const
{
    return impl->black_view;
}

GPUTextureHandle SystemTextures::get_normal_texture() const
{
    return impl->normal_texture;
}

GPUTextureViewHandle SystemTextures::get_normal_view() const
{
    return impl->normal_view;
}

GPUTextureHandle SystemTextures::get_bump_texture() const
{
    return impl->bump_texture;
}

GPUTextureViewHandle SystemTextures::get_bump_view() const
{
    return impl->bump_view;
}

GPUTextureHandle SystemTextures::get_default_pbr_texture() const
{
    return impl->default_pbr_texture;
}

GPUTextureViewHandle SystemTextures::get_default_pbr_view() const
{
    return impl->default_pbr_view;
}

GPUTextureHandle SystemTextures::get_magenta_texture() const
{
    return impl->magenta_texture;
}

GPUTextureViewHandle SystemTextures::get_magenta_view() const
{
    return impl->magenta_view;
}

GPUTextureHandle SystemTextures::get_checkerboard_texture() const
{
    return impl->checkerboard_texture;
}

GPUTextureViewHandle SystemTextures::get_checkerboard_view() const
{
    return impl->checkerboard_view;
}

GPUTextureHandle SystemTextures::get_skymap_texture() const
{
    return impl->skymap_texture;
}

GPUTextureViewHandle SystemTextures::get_skymap_view() const
{
    return impl->skymap_view;
}

GPUTextureHandle SystemTextures::get_brdf_lut_texture() const
{
    return impl->brdf_lut_texture;
}

GPUTextureViewHandle SystemTextures::get_brdf_lut_view() const
{
    return impl->brdf_lut_view;
}

GPUTextureHandle SystemTextures::get_environment_cubemap_texture() const
{
    return impl->environment_cubemap_texture;
}

GPUTextureViewHandle SystemTextures::get_environment_cubemap_view() const
{
    return impl->environment_cubemap_view;
}

GPUTextureHandle SystemTextures::get_ies_atlas_texture() const
{
    return impl->ies_atlas_texture;
}

GPUTextureViewHandle SystemTextures::get_ies_atlas_view() const
{
    return impl->ies_atlas_view;
}

GPUTextureHandle SystemTextures::get_blue_noise_texture() const
{
    return impl->blue_noise_texture;
}

GPUTextureViewHandle SystemTextures::get_blue_noise_view() const
{
    return impl->blue_noise_view;
}
