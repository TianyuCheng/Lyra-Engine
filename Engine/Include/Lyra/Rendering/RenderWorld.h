#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_WORLD_H
#define LYRA_ENGINE_RENDERING_RENDER_WORLD_H

#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Rendering/SceneCull.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Assets/Format/MaterialAsset.h>

namespace lyra
{
    struct World;
    struct AssetServer;
    struct GeometryCache;
    struct SkinningPass;
    struct SkinningJob;

    /**
     * @brief GPU-oriented scene representation and synchronization bridge from ECS World.
     *
     * Extracts active ECS scene components (Camera, Light, Mesh, SDFVolume), ensures
     * GPU buffer residency for requested presentations (Trimesh, Meshlet, BVH),
     * and prepares cullable RenderScene packets for renderers.
     */
    struct RenderWorld
    {
    public:
        RenderWorld(GeometryCache& geometry_cache, AssetServer* ams = nullptr);
        ~RenderWorld();

        RenderWorld(const RenderWorld&)            = delete;
        RenderWorld& operator=(const RenderWorld&) = delete;
        RenderWorld(RenderWorld&&)                 = delete;
        RenderWorld& operator=(RenderWorld&&)      = delete;

        /**
         * @brief Synchronize and extract the ECS world into the GPU render scene
         *        according to the active renderer's supported primitive features.
         *        todo: evolve to persistent gpu scene with spatial culling and dirty transform tracking.
         */
        void extract(
            const World&                ecs_world,
            const RendererCapabilities& capabilities,
            float                       delta_time = 0.0f);

        const RenderScene& get_scene() const { return scene; }
        RenderScene& get_scene() { return scene; }
        const RenderView& get_view() const { return view; }
        RenderView& get_view() { return view; }

        /**
         * @brief Execute a composable spatial/attribute culling query against the current RenderScene.
         */
        CullResult execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const;

        void set_asset_server(AssetServer* in_ams);

        void set_skinning_pass(SkinningPass* pass);
        auto get_skinning_jobs() const -> const Vector<SkinningJob>&;

        void set_taa_jitter(bool enabled);
        bool is_taa_jitter_enabled() const;

        void reset_temporal_history();
        void invalidate_cache();
        uint get_last_extracted_entity_count() const;

        /**
         * @brief Register an in-memory material asset directly with the RenderWorld.
         * @param guid Unique AssetID key for the material.
         * @param mat Material asset definition.
         */
        void register_material(AssetID guid, const MaterialAsset& mat);

        /**
         * @brief Register an in-memory material asset by typed handle.
         * @param handle Material asset handle.
         * @param mat Material asset definition.
         */
        void register_material(MaterialAssetHandle handle, const MaterialAsset& mat);

    private:
        struct Impl;
        RenderScene scene;
        RenderView  view;
        Own<Impl>   impl;
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_WORLD_H
