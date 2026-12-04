#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDERER_MANAGER_H
#define LYRA_ENGINE_RENDERING_RENDERER_MANAGER_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Runtime/AppTypes.h>
#include <Lyra/Rendering/FrameArena.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RendererAPI.h>

namespace lyra
{
    struct AppContext;

    /**
     * @brief manages the lifecycle, dynamic swapping, and execution of renderer plugins.
     */
    struct RendererManager
    {
    public:
        explicit RendererManager();
        virtual ~RendererManager();

        RendererManager(const RendererManager&)            = delete;
        RendererManager& operator=(const RendererManager&) = delete;

        RendererManager(RendererManager&&) noexcept            = default;
        RendererManager& operator=(RendererManager&&) noexcept = default;

        /**
         * @brief initialize renderer manager with graphics device and compiler.
         */
        void init(AppContext& context, const RendererDescriptor& desc);

        /**
         * @brief safely shut down the active renderer and unload plugins.
         */
        void shutdown(AppContext& context);

        /**
         * @brief load a renderer plugin by module name (e.g. "lyra-forward").
         */
        Result<void> load_renderer(AppContext& context, StringView plugin_name);

        /**
         * @brief load a renderer plugin by backend enum.
         */
        Result<void> load_renderer(AppContext& context, RendererBackend backend);

        /**
         * @brief dynamically swap the active renderer at runtime.
         *        Drains in-flight GPU frames, shuts down previous renderer,
         *        and instantiates the new renderer with the current viewport size.
         */
        Result<void> switch_renderer(AppContext& context, StringView plugin_name);

        /**
         * @brief dynamically swap the active renderer at runtime by backend enum.
         */
        Result<void> switch_renderer(AppContext& context, RendererBackend backend);

        /**
         * @brief notify the active renderer of viewport resize.
         */
        void resize(uint width, uint height);

        /**
         * @brief record rendering passes into a provided FrameGraphBuilder with logical targets.
         */
        auto render(const RenderFrameContext& ctx) -> FrameGraph::TextureHandle;

        /**
         * @brief execute the active renderer for the current frame using its managed FrameGraph.
         */
        void render(
            AppContext&             context,
            const RenderView&       view,
            const RenderScene&      scene,
            const Backbuffer&       target,
            GPUCommandEncoderHandle command_encoder);

        /**
         * @brief access the shared FrameGraph allocator.
         */
        FrameGraphAllocator& get_allocator() { return allocator; }
        const FrameGraphAllocator& get_allocator() const { return allocator; }

        /**
         * @brief access the shared per-frame transient arena.
         */
        FrameArena& get_arena() { return arena; }
        const FrameArena& get_arena() const { return arena; }

        /**
         * @brief render inspector controls for the active renderer.
         */
        auto inspect() -> void;

        /**
         * @brief configure the active renderer from a parsed TOML table.
         */
        auto configure(const TOML& config) -> Result<void>;

        /**
         * @brief serialize the active renderer's current configuration into a TOML table.
         */
        auto serialize() const -> Result<TOML>;

        /**
         * @brief load configuration into the active renderer from a TOML string.
         */
        auto load_config_toml(StringView toml_str) -> Result<void>;

        /**
         * @brief serialize the active renderer's current configuration to a TOML string.
         */
        auto save_config_toml() const -> Result<String>;

        /**
         * @brief load configuration from virtual file system path.
         */
        auto load_config_file(AppContext& context, FSPath vpath) -> Result<void>;

        /**
         * @brief load configuration from real OS path.
         */
        auto load_config_file(const Path& path) -> Result<void>;

        /**
         * @brief save the active renderer's configuration to a real OS path.
         */
        auto save_config_file(const Path& path) const -> Result<void>;

        bool has_active_renderer() const { return active_handle.valid() && current_plugin.is_loaded(); }
        StringView get_active_name() const { return active_name; }
        Optional<RendererBackend> get_active_backend() const { return active_backend; }

        RendererAPI* get_active_api() { return current_plugin.get_api(); }
        const RendererAPI* get_active_api() const { return current_plugin.get_api(); }
        RendererHandle get_active_handle() const { return active_handle; }

        const RendererStats& get_stats() const { return stats; }

    private:
        RendererPlugin            current_plugin;
        RendererHandle            active_handle = {};
        String                    active_name;
        Optional<RendererBackend> active_backend;
        RendererDescriptor        descriptor = {};
        RendererStats             stats      = {};
        FrameGraphAllocator       allocator;
        FrameArena                arena;
        bool                      initialized = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDERER_MANAGER_H
