#pragma once

#ifndef LYRA_ENGINE_RUNTIME_RENDER_LAYER_H
#define LYRA_ENGINE_RUNTIME_RENDER_LAYER_H

#include <Lyra/Scene/World.h>

#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/FrameScheduler.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/RendererManager.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>
#include <Lyra/Rendering/MaterialTextureTable.h>

// local import
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    struct Camera;
    struct AssetServer;
    struct ShaderCache;
    /**
     * @brief The RenderLayer manages GPU rendering infrastructure and camera ECS systems.
     *
     * Responsibilities:
     *  - Owns the shared GPU frame scheduler and its retirement queues.
     *  - Exposes convenience template method retire() to defer GPU resource destruction.
     *  - Brackets all views and skinning with RENDER_PRE and RENDER_POST.
     *  - Flushes all pending retirements at DESTROY after device idle.
     *  - Drives perspective and orthographic camera projection updates at UPDATE_POST.
     *  - Registers RenderLayer*, ResourceRetire*, and GeometryCache* on the Services.
     *
     * Resources can be retired via:
     *   services.get<ResourceRetire*>()->retire(my_buffer);
     *   services.get<RenderLayer*>()->retire(my_texture, my_view);
     */
    struct RenderLayer
    {
    public:
        /**
         * @brief Default constructor.
         */
        explicit RenderLayer();

        /**
         * @brief Register this layer on the services and bind lifecycle events.
         *        Sizes retirement and GPU arenas from the configured frames in flight.
         */
        void bind(Application& app);

        /**
         * @brief Called at UPDATE_POST: update camera projection matrices for all cameras.
         */
        void update(AppContext& context);

        /**
         * @brief Updates camera projection matrices for all Camera components in a World.
         */
        void update_camera_projection(World& world);

        /**
         * @brief Updates projection matrix for a single Camera component.
         */
        static void update_camera_projection(Camera& camera);

        /**
         * @brief Begin the GPU frame and recycle completed slots before extraction and skinning.
         */
        void pre_render(AppContext&);
        void post_render(AppContext&);

        auto get_frame_scheduler() -> FrameScheduler& { return scheduler; }

        /**
         * @brief Called at DESTROY: device idle, then drain all pending retirements.
         */
        void destroy(AppContext&);

        /**
         * @brief Immediately drain all pending retirements.
         */
        void drain();

        /**
         * @brief Handle a hot-reloaded asset by invalidating or refreshing affected GPU resources
         *        (GeometryCache, MaterialTextureTable, RenderWorld, ShaderCache, and active renderer pipelines).
         */
        void on_asset_reloaded(AssetID guid, AssetTypeID type_id);

        /**
         * @brief Total number of asset hot-reload notifications handled by this layer.
         */
        ulong get_hot_reload_count() const { return hot_reload_count; }

        /**
         * @brief Access the swappable renderer manager.
         */
        auto get_renderer_manager() -> RendererManager& { return renderer_manager; }
        auto get_renderer_manager() const -> const RendererManager& { return renderer_manager; }

        /**
         * @brief Access standard built-in fallback system textures and procedural LUTs.
         */
        auto get_system_textures() -> SystemTextures& { return system_textures; }
        auto get_system_textures() const -> const SystemTextures& { return system_textures; }

        /**
         * @brief Access standard built-in immutable GPU samplers.
         */
        auto get_system_samplers() -> SystemSamplers& { return system_samplers; }
        auto get_system_samplers() const -> const SystemSamplers& { return system_samplers; }

        /**
         * @brief Access bundled non-owning view of system textures and samplers.
         */
        auto get_system_resources() const -> SystemResources { return {&system_textures, &system_samplers, &material_texture_table}; }

        /**
         * @brief Access the engine-wide bindless material texture & sampler table.
         */
        auto get_material_texture_table() -> MaterialTextureTable& { return material_texture_table; }
        auto get_material_texture_table() const -> const MaterialTextureTable& { return material_texture_table; }

        /**
         * @brief Access extracted scene and view packets for the current frame.
         */
        auto get_extracted_scene() -> RenderScene& { return render_world.get_scene(); }
        auto get_extracted_scene() const -> const RenderScene& { return render_world.get_scene(); }
        auto get_extracted_view() -> RenderView& { return render_world.get_view(); }
        auto get_extracted_view() const -> const RenderView& { return render_world.get_view(); }
        auto get_extracted_view(RenderViewID id) -> RenderView* { return render_world.get_view(id); }
        auto get_extracted_view(RenderViewID id) const -> const RenderView* { return render_world.get_view(id); }

        auto create_render_view(const RenderViewSettings& settings = {}) -> RenderViewID { return render_world.create_view(settings); }
        bool destroy_render_view(RenderViewID id) { return render_world.destroy_view(id); }

        /**
         * @brief Access the GPU render world bridge.
         */
        auto get_render_world() -> RenderWorld& { return render_world; }
        auto get_render_world() const -> const RenderWorld& { return render_world; }

        /**
         * @brief Access the GPU geometry cache.
         */
        auto get_geometry_cache() -> GeometryCache& { return geometry_cache; }
        auto get_geometry_cache() const -> const GeometryCache& { return geometry_cache; }

        /**
         * @brief Access the composite ResourceRetire manager.
         */
        auto get_resource_retire() -> ResourceRetire& { return scheduler.get_resource_retire(); }
        auto get_resource_retire() const -> const ResourceRetire& { return scheduler.get_resource_retire(); }

        /**
         * @brief Retire a GPU resource when in-flight GPU frames complete.
         */
        template <typename... Args>
        void retire(Args&&... args)
        {
            get_resource_retire().retire(std::forward<Args>(args)...);
        }

        /**
         * @brief Access the underlying typed retirement queue for a given GPU object type.
         */
        template <typename T>
        auto& get_queue()
        {
            return get_resource_retire().get_queue<T>();
        }

    private:
        // The scheduler must outlive users of its retirement queues.
        FrameScheduler scheduler;

        // -- GPU geometry residency cache --
        GeometryCache geometry_cache;

        // -- pluggable renderer manager --
        RendererManager renderer_manager;

        // -- system fallback textures & procedural LUTs --
        SystemTextures       system_textures;
        SystemSamplers       system_samplers;
        MaterialTextureTable material_texture_table;

        // -- GPU compute skinning pass --
        SkinningPass skinning_pass;

        // -- GPU render world & extracted per-frame scene --
        RenderWorld render_world;

        // -- asset hot-reload bindings --
        AssetServer* bound_assets       = nullptr;
        ShaderCache* bound_shader_cache = nullptr;
        ulong        hot_reload_count   = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RUNTIME_RENDER_LAYER_H
