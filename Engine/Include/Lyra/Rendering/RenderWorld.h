#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_WORLD_H
#define LYRA_ENGINE_RENDERING_RENDER_WORLD_H

#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Assets/Format/MaterialAsset.h>

#include <Lyra/Rendering/SceneCull.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderViewRegistry.h>

#include <Lyra/Utilities/ECS.h>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct World;
    struct AssetServer;
    struct GeometryCache;
    struct SkinningPass;
    struct SkinningJob;
    struct MaterialTextureTable;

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
         * @brief Synchronize and extract both the primary view and the ECS scene.
         */
        void extract(
            const World&                ecs_world,
            const RendererCapabilities& capabilities,
            const FrameTimeContext&     time = {});

        /**
         * @brief Extract only scene-level data (lights, meshes, acceleration structures, skinning)
         *        once per frame, shared across all views of the same World.
         */
        void extract_scene(
            const World&                ecs_world,
            const RendererCapabilities& capabilities,
            const FrameTimeContext&     time                   = {},
            Optional<Vector3>           lod_reference_position = {});

        /**
         * @brief Extract a specific camera entity into a registered RenderViewID.
         */
        void extract_view(
            RenderViewID id,
            const World& ecs_world,
            Entity       camera_entity,
            GPUExtent2D  extent);

        /**
         * @brief Extract explicit camera parameters into a registered RenderViewID.
         */
        void extract_view(
            RenderViewID             id,
            const Camera&            cam,
            const Matrix4x4&         world_xform,
            GPUExtent2D              extent,
            Optional<CameraExposure> exposure = {});

        /**
         * @brief Resolve and extract the highest-priority active camera in ecs_world into a RenderViewID.
         */
        void extract_primary_view(
            RenderViewID id,
            const World& ecs_world,
            GPUExtent2D  extent);

        auto create_view(const RenderViewSettings& settings = {}) -> RenderViewID;
        bool destroy_view(RenderViewID id);
        auto get_default_view_id() const -> RenderViewID;

        auto get_view_registry() const -> const RenderViewRegistry&;
        auto get_view_registry() -> RenderViewRegistry&;

        auto get_scene() const -> const RenderScene& { return scene; }
        auto get_scene() -> RenderScene& { return scene; }

        auto get_view(RenderViewID id) const -> const RenderView*;
        auto get_view(RenderViewID id) -> RenderView*;

        auto get_view() const -> const RenderView&;
        auto get_view() -> RenderView&;

        /**
         * @brief Execute a composable spatial/attribute culling query against the current RenderScene.
         */
        auto execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const -> CullResult;

        void set_asset_server(AssetServer* in_ams);

        void set_material_texture_table(const MaterialTextureTable* table);

        void set_skinning_pass(SkinningPass* pass);
        auto get_skinning_jobs() const -> const Vector<SkinningJob>&;

        void set_taa_jitter(bool enabled);
        void set_taa_jitter(RenderViewID id, bool enabled);
        bool is_taa_jitter_enabled() const;
        bool is_taa_jitter_enabled(RenderViewID id) const;

        void reset_temporal_history();
        void reset_temporal_history(RenderViewID id);
        void invalidate_cache();
        void invalidate_mesh(AssetID mesh_guid);
        void invalidate_material(AssetID material_guid);
        void invalidate_texture(AssetID texture_guid);
        void invalidate_material_shader(StringView shader_id = "");

        /**
         * @brief Mark or unmark an entity as hidden in the editor viewport without mutating authored ECS components.
         */
        void set_editor_entity_hidden(Entity entity, bool hidden);
        void clear_editor_hidden_entities();

        /**
         * @brief Enable or disable the optional full transform consistency check scan.
         *
         * When disabled (default), RenderWorld relies on ECS observers (on_construct/on_update/on_destroy)
         * for transform updates so static scenes avoid an O(N) transform scan every frame.
         */
        void set_validate_transform_sync(bool enabled);
        bool is_validate_transform_sync_enabled() const;

        uint get_last_extracted_entity_count() const;
        uint get_last_inspected_record_count() const;
        uint get_last_lod_inspected_count() const;
        uint get_last_invalidation_scanned_meshes() const;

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

        /**
         * @brief Update a single dynamic parameter on a registered material and mark referencing
         *        meshes for lightweight material-only re-packing (avoiding geometry/LOD re-extraction).
         * @return true if the material is registered and was updated.
         */
        bool set_material_param(AssetID guid, StringView key, const MaterialParamValue& value);
        bool set_material_param(MaterialAssetHandle handle, StringView key, const MaterialParamValue& value);

        /**
         * @brief Update a single texture binding on a registered material and mark referencing
         *        meshes for lightweight material-only re-packing.
         * @return true if the material is registered and was updated.
         */
        bool set_material_texture(AssetID guid, StringView key, TextureAssetHandle texture);
        bool set_material_texture(MaterialAssetHandle handle, StringView key, TextureAssetHandle texture);

    private:
        struct Impl;
        RenderScene scene;
        Own<Impl>   impl;
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_WORLD_H
