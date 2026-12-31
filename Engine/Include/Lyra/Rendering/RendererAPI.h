#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDERER_API_H
#define LYRA_ENGINE_RENDERING_RENDERER_API_H

#include <Lyra/Runtime/AppTypes.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/SceneCull.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderEvent.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/ViewUniforms.h>
#include <Lyra/Rendering/FrameUniforms.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/SceneLighting.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Utilities/Plugin.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{
    struct FileLoader;
    struct ShaderCache;
    struct ResourceRetire;
    struct SystemResources;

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
     * @brief initialization context shared across modular rendering passes and renderers.
     */
    struct RenderInitContext
    {
        GPUDevice        device           = {};
        Compiler         compiler         = {};
        SystemResources* system_resources = nullptr;
        ShaderCache*     shader_cache     = nullptr;
        FileLoader*      file_loader      = nullptr;

        static RenderInitContext from(const RendererDescriptor& desc, SystemResources& sys_res)
        {
            return {
                .device           = desc.device,
                .compiler         = desc.compiler,
                .system_resources = &sys_res,
                .shader_cache     = desc.shader_cache,
                .file_loader      = desc.file_loader,
            };
        }
    };

    /**
     * @brief Non-owning view of engine-wide persistent services passed to renderers and features.
     */
    struct RenderServices
    {
        Services* ptr = nullptr;

        RenderServices() = default;
        RenderServices(Services* services) : ptr(services) {}

        template <typename T>
        decltype(auto) get() const
        {
            return ptr->get<T>();
        }

        template <typename T>
        decltype(auto) try_get() const
        {
            using Ptr = decltype(ptr->try_get<T>());
            return ptr ? ptr->try_get<T>() : static_cast<Ptr>(nullptr);
        }

        const RenderServices* operator->() const { return this; }
        explicit              operator bool() const { return ptr != nullptr; }
    };

    /**
     * @brief Per-frame typed blackboard for sharing transient data across render features and passes.
     */
    struct RenderFrameData : Services
    {
        using Services::Services;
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

        // shared per-frame timing & global uniforms (uploaded once per frame and cached across passes)
        FrameUniforms* frame_uniforms = nullptr;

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
        FrameTimeContext time          = {};
        Vector2          camera_jitter = {0.0f, 0.0f};

        // engine service locator (borrow persistent infrastructure)
        RenderServices services = {};

        // per-frame typed data sharing (backed by frame_arena)
        RenderFrameData* frame_data  = nullptr;
        MemoryArena*     frame_arena = nullptr;

        // renderer-initiated scene culling
        const RenderWorld* render_world = nullptr;

        auto cull() const -> CullQuery { return CullQuery(render_world); }

        // RenderEvent dispatcher (bound by RendererManager)
        void (*invoke_event)(void* user_data, RenderEvent event, const RenderFrameContext& ctx) = nullptr;
        void* event_user_data                                                                   = nullptr;

        void invoke(RenderEvent event) const
        {
            if (invoke_event) {
                invoke_event(event_user_data, event, *this);
            }
        }

        template <RenderEvent E>
        void invoke() const
        {
            invoke(E);
        }

        template <typename T, typename... Args>
        T* publish(Args&&... args) const
        {
            if (!frame_data || !frame_arena) {
                return nullptr;
            }
            T* obj = frame_arena->allocate<T>(std::forward<Args>(args)...);
            if (obj) {
                frame_data->set<T>(*obj);
            }
            return obj;
        }
    };

    /**
     * @brief C-style ABI interface for pluggable renderer implementations.
     */
    struct RendererAPI
    {
        // identification, requirements & capabilities
        auto (*get_name)() -> CString;
        auto (*get_requirements)() -> RendererRequirements;
        auto (*get_capabilities)() -> RendererCapabilities;

        // lifecycle
        bool (*create_renderer)(RendererHandle& out_handle, const RendererDescriptor& descriptor);
        void (*delete_renderer)(RendererHandle handle);

        // configuration & inspection (renderer-agnostic)
        bool (*configure)(RendererHandle handle, const TOML& config);
        TOML (*serialize)(RendererHandle handle);
        void (*inspect)(RendererHandle handle);

        // telemetry
        void (*get_statistics)(RendererHandle handle, RendererStats& out_stats);

        // frame dimension
        void (*resize)(RendererHandle handle, uint width, uint height);

        // hot-reload pipeline invalidation (optional; model_id == 0 invalidates all shader pipelines)
        void (*invalidate_shaders)(RendererHandle handle, GUID model_id, ResourceRetire* retire);

        // frame construction
        auto (*build_frame)(RendererHandle handle, const RenderFrameContext& ctx) -> RenderFrameOutputs;
    };

    using RendererPlugin = Plugin<RendererAPI>;

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDERER_API_H
