#pragma once

#ifndef LYRA_TOOLKIT_PLAYER_RENDERER_H
#define LYRA_TOOLKIT_PLAYER_RENDERER_H

#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererTypes.h>

namespace lyra
{
    /**
     * @brief Standalone swapchain renderer for lyra-player.
     *
     * Loads the configured renderer backend, loads the startup scene, renders the
     * active camera directly to the swapchain backbuffer, and composites optional
     * UILayer overlays before presenting.
     */
    struct PlayerRenderer
    {
    public:
        RendererBackend backend       = RendererBackend::FORWARD;
        Path            startup_scene = {};

        void bind(Application& app);

    private:
        void init(AppContext& context);
        void update(AppContext& context);
        void render(AppContext& context);
        void destroy(AppContext& context);
        void ensure_depth_buffer(AppContext& context, GPUExtent2D extent);

    private:
        GPUTexture     depth_texture;
        GPUTextureView depth_view;
        SceneNode      camera_node;
        RenderViewID   view_id = {};
        MemoryArena    frame_arena{64 * 1024};
    };
} // namespace lyra

#endif // LYRA_TOOLKIT_PLAYER_RENDERER_H
