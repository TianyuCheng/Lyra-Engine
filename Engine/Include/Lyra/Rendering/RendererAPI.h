#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDERER_API_H
#define LYRA_ENGINE_RENDERING_RENDERER_API_H

#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Runtime/AppTypes.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/ViewUniforms.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/RendererTypes.h>

namespace lyra
{
    /**
     * @brief common auxiliary render targets published by renderers for engine passes and editor tools.
     */
    struct RenderFrameOutputs
    {
        FrameGraph::TextureHandle color;
        FrameGraph::TextureHandle depth;
        FrameGraph::TextureHandle normal;
        FrameGraph::TextureHandle velocity;
        FrameGraph::TextureHandle picking;
    };

    /**
     * @brief frame context provided to a renderer plugin during FrameGraph pass recording.
     */
    struct RenderFrameContext
    {
        // FrameGraph pass recorder
        FrameGraphBuilder& builder;

        // scene & primary camera view
        const RenderView&  view;
        const RenderScene& scene;

        // shared camera / view uniforms (uploaded once per frame and cached across passes)
        ViewUniforms* view_uniforms = nullptr;

        // shared scene lighting (uploaded once per frame and cached across passes)
        SceneLighting* scene_lighting = nullptr;

        // primary targets
        FrameGraph::TextureHandle color_target;
        FrameGraph::TextureHandle depth_target;

        // primary formats
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT;

        // resolutions (decouples internal render resolution from presentation target for DRS/FSR)
        GPUExtent2D render_extent  = {0, 0};
        GPUExtent2D display_extent = {0, 0};

        // temporal & reconstruction state
        RenderFrameTime time          = {};
        Vector2         camera_jitter = {0.0f, 0.0f};

        // optional output channel bundle (replaces fragile one-off pointers)
        RenderFrameOutputs* outputs = nullptr;

        // engine service locator (borrow persistent infrastructure)
        Services* services = nullptr;
    };

    /**
     * @brief C-style ABI interface for pluggable renderer implementations.
     */
    struct RendererAPI
    {
        // identification & capabilities
        auto (*get_name)() -> CString                     = nullptr;
        auto (*get_capabilities)() -> RendererCapabilities = nullptr;

        // lifecycle
        bool (*create_renderer)(RendererHandle& out_handle, const RendererDescriptor& descriptor) = nullptr;
        void (*delete_renderer)(RendererHandle handle)                                            = nullptr;

        // configuration & inspection (renderer-agnostic)
        bool (*configure)(RendererHandle handle, const TOML& config) = nullptr;
        TOML (*serialize)(RendererHandle handle)                     = nullptr;
        void (*inspect)(RendererHandle handle)                       = nullptr;

        // telemetry
        void (*get_statistics)(RendererHandle handle, RendererStats& out_stats) = nullptr;

        // frame dimension
        void (*resize)(RendererHandle handle, uint width, uint height) = nullptr;

        // frame execution
        auto (*render)(RendererHandle handle, const RenderFrameContext& ctx) -> FrameGraph::TextureHandle = nullptr;
    };

    using RendererPlugin = Plugin<RendererAPI>;

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDERER_API_H
