#pragma once

#ifndef LYRA_ENGINE_GRAPHICS_RHIINTEROP_H
#define LYRA_ENGINE_GRAPHICS_RHIINTEROP_H

#include <Lyra/Graphics/RHIUtils.h>

namespace lyra
{
    /**
     * @brief Native graphics API handles for external SDK adapters (e.g., FSR, ImGui).
     *        Excluded from umbrella headers; include this header only in external SDK interop code.
     */
    struct RHIInterop
    {
        void* adapter                                        = nullptr; // VkPhysicalDevice or IDXGIAdapter*
        void* device                                         = nullptr; // VkDevice or ID3D12Device*
        void* (*get_buffer)(GPUBufferHandle)                 = nullptr;
        void* (*get_texture)(GPUTextureHandle)               = nullptr;
        void* (*get_command_buffer)(GPUCommandEncoderHandle) = nullptr;
    };

} // namespace lyra

#endif // LYRA_ENGINE_GRAPHICS_RHIINTEROP_H
