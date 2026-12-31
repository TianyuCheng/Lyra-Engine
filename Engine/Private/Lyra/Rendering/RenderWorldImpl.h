#pragma once

#ifndef LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H
#define LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H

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
            Entity                   entity                 = entt::null;
            bool                     is_skinned             = false;
            bool                     cast_shadows           = true;
            Matrix4x4                world_xform            = Matrix4x4(1.0f);
            Matrix4x4                prev_xform             = Matrix4x4(1.0f);
            Vector3                  cached_local_pos       = Vector3(0.0f);
            Quaternion               cached_local_rot       = glm::identity<Quaternion>();
            Vector3                  cached_local_scale     = Vector3(1.0f);
            Bounds3D                 local_bounds           = {};
            Bounds3D                 world_bounds           = {};
            uint                     selected_lod           = 0;
            const MeshGeometryEntry* geometry_entry         = nullptr;
            MaterialAssetHandle      default_material       = {};
            ShadingModelID           default_model_id       = 0;
            MaterialParams           default_params         = {};
            Vector<uint8_t>          default_packed_params  = {};
            CustomPipelineID         default_pipe           = {};
            uint                     mesh_first             = 0;
            uint                     mesh_count             = 0;
            uint                     meshlet_first          = 0;
            uint                     meshlet_count          = 0;
            uint                     bvh_first              = 0;
            uint                     bvh_count              = 0;
            bool                     dirty_assets           = true;
            bool                     dirty_transform        = true;
            bool                     dirty_lod              = false;
            bool                     dirty_material         = false;
            bool                     dirty_queued           = false;
            bool                     dirty_transform_queued = false;
            bool                     dirty_lod_queued       = false;
            bool                     dirty_material_queued  = false;
            bool                     pending_params_pack    = false;
            bool                     in_multi_lod_list      = false;
            bool                     alive                  = true;
            AssetID                  resolved_mesh_guid     = 0;
            AssetID                  requested_mesh_guid    = 0;
        };

        Impl(RenderScene& in_scene, GeometryCache& in_geometry_cache, AssetServer* in_ams)
            : scene(in_scene), geometry_cache(in_geometry_cache), asset_server(in_ams)
        {
            default_view_id = view_registry.create_view();
        }

        ~Impl()
        {
            release_ray_tracing_scene();
            unbind_world_observers();
        }

        void bind_world_observers(const World& ecs_world);
        void unbind_world_observers();
        void sync_octree_entity(Entity entity, const Bounds3D& world_bounds);
        void remove_octree_entity(Entity entity);
        void index_material_deps(AssetID mat_guid, const MaterialAsset& mat);
        void unindex_material_deps(AssetID mat_guid);
        void index_retained_mesh_deps(uint rec_idx);
        void unindex_retained_mesh_deps(uint rec_idx);
        void clear_mesh_dependency_indices();
        void on_mesh_dirty(Registry& reg, Entity entity);
        void on_mesh_destroyed(Registry& reg, Entity entity);
        void on_transform_dirty(Registry& reg, Entity entity);
        void extract(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time);
        void extract_scene(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time, Optional<Vector3> lod_reference_position);
        void extract_view(RenderViewID id, const World& ecs_world, Entity camera_entity, GPUExtent2D extent);
        void extract_view(RenderViewID id, const Camera& cam, const Matrix4x4& world_xform, GPUExtent2D extent, const CameraExposure* exposure);
        void extract_primary_view(RenderViewID id, const World& ecs_world, GPUExtent2D extent);
        void extract_view_into_state(RenderViewState& state, const Camera& cam, const Matrix4x4& world_xform, GPUExtent2D extent, const CameraExposure* exposure);
        void set_view_invalid(RenderViewState& state, GPUExtent2D extent, RenderViewStatus status);
        void extract_lights(const World& ecs_world);
        void extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities, Optional<Vector3> lod_reference_position);
        void extract_sdfs(const World& ecs_world);
        void extract_volumes(const World& ecs_world);
        void extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities);
        void build_acceleration_structures(const RendererCapabilities& capabilities);
        void reset_temporal_history();
        void reset_temporal_history(RenderViewID id);
        void invalidate_cache();
        void invalidate_mesh(AssetID mesh_guid);
        void invalidate_material(AssetID material_guid);
        void invalidate_texture(AssetID texture_guid);
        void invalidate_material_shader(StringView shader_id);
        void set_editor_entity_hidden(Entity entity, bool hidden);
        void clear_editor_hidden_entities();
        bool is_entity_editor_hidden(Entity entity) const { return editor_hidden_entities.contains(entity); }
        auto execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const -> CullResult;

        RenderScene&                    scene;
        RenderViewRegistry              view_registry;
        RenderViewID                    default_view_id = {};
        GeometryCache&                  geometry_cache;
        AssetServer*                    asset_server           = nullptr;
        const MaterialTextureTable*     material_texture_table = nullptr;
        SkinningPass*                   skinning_pass          = nullptr;
        Vector<SkinningJob>             skinning_jobs;
        HashMap<AssetID, MaterialAsset> registered_materials;
        HashMap<Entity, Matrix4x4>      prev_entity_transforms;
        HashMap<Entity, Matrix4x4>      scratch_entity_transforms;
        void                            release_ray_tracing_scene();
        GPUTlas                         persistent_tlas;
        GPUBuffer                       rt_vertices, rt_indices, rt_materials, rt_lights;
        bool                            rt_dirty = true;

        // retained incremental mesh cache & ECS dirty tracking
        Vector<RetainedMeshRecord> retained_meshes;
        HashMap<Entity, uint>      entity_to_retained_idx;
        Vector<uint>               retained_skinned_indices;
        Vector<uint>               retained_multi_lod_indices;
        SceneOctTree               mesh_octree{Bounds3D(Vector3(-100000.0f), Vector3(100000.0f))};
        HashSet<Entity>            out_of_bounds_mesh_entities;
        HashSet<Entity>            dirty_asset_entities;
        Vector<uint>               dirty_transform_indices;
        Vector<uint>               dirty_lod_indices;
        HashSet<AssetID>           dirty_material_guids;
        Vector<uint>               dirty_material_indices;
        Vector<uint>               pending_params_pack_indices;
        HashSet<Entity>            removed_mesh_entities;
        HashSet<Entity>            editor_hidden_entities;
        Vector<uint>               moved_last_frame_indices;

        // Reverse dependency indices for targeted O(dependents) hot-reload invalidation (S5)
        HashMap<AssetID, HashSet<AssetID>>        texture_to_materials;
        HashMap<AssetID, Vector<AssetID>>         material_indexed_textures;
        HashMap<ShadingModelID, HashSet<AssetID>> shader_to_materials;
        HashMap<AssetID, ShadingModelID>          material_indexed_shader;
        HashMap<AssetID, HashSet<uint>>           material_to_meshes;
        HashMap<ShadingModelID, HashSet<uint>>    shader_to_meshes;
        HashMap<AssetID, HashSet<uint>>           mesh_to_retained;
        HashMap<uint, Vector<AssetID>>            rec_indexed_materials;
        HashMap<uint, Vector<ShadingModelID>>     rec_indexed_shaders;
        HashMap<uint, AssetID>                    rec_indexed_mesh;

        const World*             bound_world                      = nullptr;
        std::weak_ptr<uint8_t>   bound_world_token                = {};
        Vector<entt::connection> ecs_connections                  = {};
        PrimitiveSupports        cached_primitive_support         = {};
        bool                     needs_full_rebuild               = true;
        bool                     has_prev_lod_camera              = false;
        bool                     validate_transform_sync          = false;
        Vector3                  prev_lod_camera_pos              = Vector3(0.0f);
        uint                     last_extracted_entity_count      = 0;
        uint                     last_records_inspected_count     = 0;
        uint                     last_lod_inspected_count         = 0;
        uint                     last_invalidation_scanned_meshes = 0;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_RENDERING_RENDER_WORLD_IMPL_H
