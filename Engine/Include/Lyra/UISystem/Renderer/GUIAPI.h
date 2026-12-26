#pragma once

#ifndef LYRA_ENGINE_UISYSTEM_RENDERER_GUIAPI_H
#define LYRA_ENGINE_UISYSTEM_RENDERER_GUIAPI_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/UISystem/Renderer/GUIEnums.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Handle.h>
#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    struct GUI;

    struct GUIDescriptor
    {
        WindowHandle     window;  // primary window
        GPUSurfaceHandle surface; // primary surface/swapchain
        CompilerHandle   compiler;

        // options
        bool             docking   = false;
        bool             viewports = false;
        float            font_size = 16.0f;
        uint             width     = 960;
        uint             height    = 540;
        GPUTextureFormat format    = GPUTextureFormat::RGBA8UNORM;
        Path             layout_path; ///< Empty disables layout persistence.
    };

    using GUIHandle = TypedPointerHandle<GUI>;

    using GUITextureHandle = TypedEnumHandle<GUIObject, GUIObject::TEXTURE, ulong>;

    struct GUIAPI
    {
        // api name
        CString (*get_api_name)();

        bool (*create_gui)(GUIHandle& gui, const GUIDescriptor& descriptor);
        void (*delete_gui)(GUIHandle gui);
        void (*update_gui)(GUIHandle gui);
        void (*resize_gui)(GUIHandle gui);

        void (*new_frame)(GUIHandle gui);
        void (*end_frame)(GUIHandle gui);

        bool (*has_draw_data)(GUIHandle gui);

        auto (*create_texture)(GUIHandle gui, GPUTextureHandle texture, GPUTextureViewHandle view) -> GUITextureHandle;
        void (*delete_texture)(GUIHandle gui, GUITextureHandle texid);

        void (*render_main_viewport)(GUIHandle gui, GPUCommandEncoderHandle cmdbuffer, GPUTextureViewHandle backbuffer, GPULoadOp load_op);
        void (*render_side_viewports)(GUIHandle gui);
    };

} // namespace lyra

#endif // LYRA_ENGINE_UISYSTEM_RENDERER_GUIAPI_H
