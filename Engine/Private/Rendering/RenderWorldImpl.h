#pragma once

#ifndef LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H
#define LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H

#include <memory>
#include <Lyra/Scene/World.h>
#include <Lyra/Scene/OctTree.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>

namespace lyra
{
    struct RenderWorld::Impl
    {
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

        Impl(RenderScene& in_scene, RenderView& in_view, GeometryCache& in_geometry_cache, AssetServer* in_ams)
            : scene(in_scene), view(in_view), geometry_cache(in_geometry_cache), asset_server(in_ams)
        {
        }

        ~Impl()
        {
            unbind_world_observers();
        }

        void bind_world_observers(const World& ecs_world);
        void unbind_world_observers();
        void sync_octree_entity(Entity entity, const Bounds3D& world_bounds);
        void remove_octree_entity(Entity entity);
        void on_mesh_dirty(Registry& reg, Entity entity);
        void on_mesh_destroyed(Registry& reg, Entity entity);
        void on_transform_dirty(Registry& reg, Entity entity);
        void extract(const World& ecs_world, const RendererCapabilities& capabilities, float delta_time);
        void extract_view(const World& ecs_world);
        void extract_lights(const World& ecs_world);
        void extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities);
        void extract_sdfs(const World& ecs_world);
        void extract_volumes(const World& ecs_world);
        void extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities);
        void build_acceleration_structures(const RendererCapabilities& capabilities);
        void reset_temporal_history();
        void invalidate_cache();
        CullResult execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const;

        RenderScene&                    scene;
        RenderView&                     view;
        GeometryCache&                  geometry_cache;
        AssetServer*                    asset_server  = nullptr;
        SkinningPass*                   skinning_pass = nullptr;
        Vector<SkinningJob>             skinning_jobs;
        HashMap<AssetID, MaterialAsset> registered_materials;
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

#endif // LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H
