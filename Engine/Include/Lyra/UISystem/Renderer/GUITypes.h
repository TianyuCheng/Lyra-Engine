#pragma once

#ifndef LYRA_ENGINE_UISYSTEM_RENDERER_GUITYPES_H
#define LYRA_ENGINE_UISYSTEM_RENDERER_GUITYPES_H

#include <Lyra/Utilities/Pointer.h>
#include <Lyra/UISystem/Renderer/GUIAPI.h>

namespace lyra
{
    struct GUITexture
    {
        GUITextureHandle texid;
    };

    struct GUIRenderer
    {
        // implicit conversion
        GUIRenderer() : handle() {}
        GUIRenderer(GUIHandle handle) : handle(handle) {}

        // implicit conversion
        operator GUIHandle() { return handle; }
        operator GUIHandle() const { return handle; }

        static auto api() -> GUIAPI*;

        static auto init(const GUIDescriptor& descriptor) -> OwnedResource<GUIRenderer>;

        void destroy() const { GUIRenderer::api()->delete_gui(handle); }

        void update() const { GUIRenderer::api()->update_gui(handle); }

        void resize() const { GUIRenderer::api()->resize_gui(handle); }

        void new_frame() const { GUIRenderer::api()->new_frame(handle); }

        void end_frame() const { GUIRenderer::api()->end_frame(handle); }

        // GUIRenderer will be responsible for managing GPUTexture / GPUTextureView deletion upon delete_image
        // ownership of GPUTextureHandle and GPUTextureViewHandle will be taken over
        GUITexture create_texture(GPUTextureHandle texture, GPUTextureViewHandle texview) const
        {
            auto texid = GUIRenderer::api()->create_texture(handle, texture, texview);
            return GUITexture{texid};
        }

        // GUIRenderer will be responsible for managing GPUTextureView deletion upon delete_texture
        GUITexture create_texture(GPUTextureViewHandle texview) const
        {
            auto texid = GUIRenderer::api()->create_texture(handle, GPUTextureHandle(), texview);
            return GUITexture{texid};
        }

        void delete_texture(GUITexture texture) const
        {
            return GUIRenderer::api()->delete_texture(handle, texture.texid);
        }

        void render_main_viewport(GPUCommandBuffer cmdbuffer, GPUTextureViewHandle backbuffer, GPULoadOp load_op = GPULoadOp::CLEAR) const
        {
            GUIRenderer::api()->render_main_viewport(handle, cmdbuffer, backbuffer, load_op);
        }

        void render_side_viewports() const
        {
            GUIRenderer::api()->render_side_viewports(handle);
        }

        /// @brief Whether the completed frame has main viewport content to draw.
        bool has_draw_data() const { return api()->has_draw_data(handle); }

    private:
        GUIHandle handle;
    };

} // namespace lyra

#endif // LYRA_ENGINE_UISYSTEM_RENDERER_GUITYPES_H
