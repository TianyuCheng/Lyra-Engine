#pragma once

#ifndef LYRA_ENGINE_PRIVATE_GRAPHICS_RHI_HEADLESS_OVERLAY_H
#define LYRA_ENGINE_PRIVATE_GRAPHICS_RHI_HEADLESS_OVERLAY_H

#include <Lyra/Graphics/RHIAPI.h>

namespace lyra
{
    /**
     * @brief Transparent RenderAPI surface overlay for headless RHI instances.
     *
     * Overrides the 7 surface/swapchain function pointers on a headless RHI slot's
     * RenderAPI table with a backend-agnostic offscreen ring buffer built purely on
     * standard RHI resources (GPUTexture, GPUTextureView, GPUFence).
     */
    struct RHIHeadlessOverlay
    {
        static auto init(uint rhi_slot, RenderAPI* base_api) -> RenderAPI*;
        static void shutdown(uint rhi_slot);
    };

} // namespace lyra

#endif // LYRA_ENGINE_PRIVATE_GRAPHICS_RHI_HEADLESS_OVERLAY_H
