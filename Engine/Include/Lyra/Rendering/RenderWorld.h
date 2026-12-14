#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_WORLD_H
#define LYRA_ENGINE_RENDERING_RENDER_WORLD_H

#include <memory>
#include <Lyra/Scene/World.h>
#include <Lyra/Scene/OctTree.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SceneCull.h>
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
        ~RenderWorld();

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

        void set_asset_server(AssetServer* in_ams) { asset_server = in_ams; }

        void set_skinning_pass(SkinningPass* pass) { skinning_pass = pass; }
        auto get_skinning_jobs() const { return skinning_jobs; }

        void set_taa_jitter(bool enabled) { taa_jitter_enabled = enabled; }
        bool is_taa_jitter_enabled() const { return taa_jitter_enabled; }

        void reset_temporal_history();
        void invalidate_cache();
        uint get_last_extracted_entity_count() const { return last_extracted_entity_count; }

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
        void bind_world_observers(const World& ecs_world);
        void unbind_world_observers();
        void sync_octree_entity(Entity entity, const Bounds3D& world_bounds);
        void remove_octree_entity(Entity entity);
        void on_mesh_dirty(Registry& reg, Entity entity);
        void on_mesh_destroyed(Registry& reg, Entity entity);
        void on_transform_dirty(Registry& reg, Entity entity);
        void extract_view(const World& ecs_world);
        void extract_lights(const World& ecs_world);
        void extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities);
        void extract_sdfs(const World& ecs_world);
        void extract_volumes(const World& ecs_world);
        void extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities);
        void build_acceleration_structures(const RendererCapabilities& capabilities);

    private:
        struct RetainedMeshRecord
        {
            Entity                   entity           = entt::null;
            bool                     is_skinned       = false;
            bool                     cast_shadows     = true;
            Matrix4x4                world_xform        = Matrix4x4(1.0f);
            Matrix4x4                prev_xform         = Matrix4x4(1.0f);
            Vector3                  cached_local_pos   = Vector3(0.0f);
            Quaternion               cached_local_rot   = glm::identity<Quaternion>();
            Vector3                  cached_local_scale = Vector3(1.0f);
            Bounds3D                 local_bounds     = {};
            Bounds3D                 world_bounds     = {};
            uint                     selected_lod     = 0;
            const MeshGeometryEntry* geometry_entry   = nullptr;
            MaterialAssetHandle      default_material = {};
            ShadingModelID           default_model_id = BuiltinShadingModels::STANDARD;
            MaterialParams           default_params   = {};
            CustomPipelineID         default_pipe     = {};
            uint                     mesh_first       = 0;
            uint                     mesh_count       = 0;
            uint                     meshlet_first    = 0;
            uint                     meshlet_count    = 0;
            uint                     bvh_first        = 0;
            uint                     bvh_count        = 0;
            bool                     dirty_assets     = true;
            bool                     dirty_transform  = true;
            bool                     alive            = true;
        };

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
        HashMap<Entity, Matrix4x4>      scratch_entity_transforms;
        GPUTlasHandle                   persistent_tlas          = {};
        uint                            persistent_tlas_capacity = 0;

        // retained incremental mesh cache & ECS dirty tracking
        Vector<RetainedMeshRecord>     retained_meshes;
        HashMap<Entity, uint>          entity_to_retained_idx;
        Vector<uint>                   retained_skinned_indices;
        SceneOctTree                   mesh_octree{Bounds3D(Vector3(-100000.0f), Vector3(100000.0f))};
        HashSet<Entity>                out_of_bounds_mesh_entities;
        HashSet<Entity>                dirty_asset_entities;
        HashSet<Entity>                dirty_transform_entities;
        HashSet<Entity>                removed_mesh_entities;
        Vector<Entity>                 moved_last_frame_entities;
        const World*                   bound_world                 = nullptr;
        std::weak_ptr<uint8_t>         bound_world_token           = {};
        Vector<entt::connection>       ecs_connections             = {};
        PrimitiveSupports              cached_primitive_support    = {};
        bool                           needs_full_rebuild          = true;
        bool                           has_prev_lod_camera         = false;
        Vector3                        prev_lod_camera_pos         = Vector3(0.0f);
        uint                           last_extracted_entity_count = 0;
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_WORLD_H
