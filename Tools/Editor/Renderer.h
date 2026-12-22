#pragma once

#ifndef LYRA_SAMPLES_EDITOR_RENDERER_H
#define LYRA_SAMPLES_EDITOR_RENDERER_H

#include <Lyra/Lyra.hpp>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Utilities/Memory.h>

namespace lyra
{
    class EditorRenderer
    {
    public:
        void bind(Application& app);
        void render(const GPUSurfaceTexture& swapchain, AppContext& context, GPUCommandBuffer command);

    private:
        void init(AppContext& context);
        void update(AppContext& context);
        void destroy(AppContext& context);

    private:
        RenderFeatureSet features;

        GPUTexture     depth_texture;
        GPUTextureView depth_view;

        SceneNode    camera_node;
        RenderViewID scene_view_id = {};
        MemoryArena  frame_arena{64 * 1024};
    };
} // namespace lyra

#endif // LYRA_SAMPLES_EDITOR_RENDERER_H
