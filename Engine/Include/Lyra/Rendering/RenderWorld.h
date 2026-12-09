#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_WORLD_H
#define LYRA_ENGINE_RENDERING_RENDER_WORLD_H

#include <Lyra/Scene/World.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>

namespace lyra
{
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
        ~RenderWorld() = default;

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

        void set_asset_server(AssetServer* in_ams) { asset_server = in_ams; }

        void set_skinning_pass(SkinningPass* pass) { skinning_pass = pass; }
        auto get_skinning_jobs() const { return skinning_jobs; }

        void set_taa_jitter(bool enabled) { taa_jitter_enabled = enabled; }
        bool is_taa_jitter_enabled() const { return taa_jitter_enabled; }

        void reset_temporal_history();

        /**
         * @brief Register an in-memory material asset directly with the RenderWorld.
         * @param guid Unique AssetID key for the material.
         * @param mat Material asset definition.
         */
        void register_material(AssetID guid, const MaterialAsset& mat) { registered_materials[guid] = mat; }

        /**
         * @brief Register an in-memory material asset by typed handle.
         * @param handle Material asset handle.
         * @param mat Material asset definition.
         */
        void register_material(MaterialAssetHandle handle, const MaterialAsset& mat) { registered_materials[handle.guid] = mat; }

    private:
        void extract_view(const World& ecs_world);
        void extract_lights(const World& ecs_world);
        void extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities);
        void extract_sdfs(const World& ecs_world);
        void extract_volumes(const World& ecs_world);
        void extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities);
        void build_acceleration_structures(const RendererCapabilities& capabilities);

    private:
        GeometryCache&                  geometry_cache;
        AssetServer*                    asset_server  = nullptr;
        SkinningPass*                   skinning_pass = nullptr;
        Vector<SkinningJob>             skinning_jobs;
        HashMap<AssetID, MaterialAsset> registered_materials;
        RenderScene                     scene;
        RenderView                      view;
        bool                            taa_jitter_enabled              = false;
        bool                            has_prev_view                   = false;
        uint                            frame_index                     = 0;
        Matrix4x4                       prev_unjittered_view_projection = Matrix4x4(1.0f);
        HashMap<Entity, Matrix4x4>      prev_entity_transforms;
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_WORLD_H
