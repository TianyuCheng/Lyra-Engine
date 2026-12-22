#include <Lyra/Scene/World.h>
#include <Lyra/Scene/OctTree.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Geometry.h>

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

#include <Lyra/Components/Sun.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/SDFVolume.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Components/VolumeMedium.h>
#include <Lyra/Components/GaussianSplat.h>

#include <Lyra/Rendering/MeshLOD.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/RenderWorldImpl.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

using namespace lyra;

RenderWorld::RenderWorld(GeometryCache& geometry_cache, AssetServer* ams)
    : impl(std::make_unique<Impl>(scene, geometry_cache, ams))
{
}

RenderWorld::~RenderWorld() = default;

void RenderWorld::extract(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time)
{
    impl->extract(ecs_world, capabilities, time);
}

void RenderWorld::extract_scene(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time, Optional<Vector3> lod_reference_position)
{
    impl->extract_scene(ecs_world, capabilities, time, lod_reference_position);
}

void RenderWorld::extract_view(RenderViewID id, const World& ecs_world, Entity camera_entity, GPUExtent2D extent)
{
    impl->extract_view(id, ecs_world, camera_entity, extent);
}

void RenderWorld::extract_view(RenderViewID id, const Camera& cam, const Matrix4x4& world_xform, GPUExtent2D extent, Optional<CameraExposure> exposure)
{
    impl->extract_view(id, cam, world_xform, extent, exposure ? &(*exposure) : nullptr);
}

void RenderWorld::extract_primary_view(RenderViewID id, const World& ecs_world, GPUExtent2D extent)
{
    impl->extract_primary_view(id, ecs_world, extent);
}

RenderViewID RenderWorld::create_view(const RenderViewSettings& settings)
{
    return impl->view_registry.create_view(settings);
}

bool RenderWorld::destroy_view(RenderViewID id)
{
    if (id == impl->default_view_id) {
        return false;
    }
    return impl->view_registry.destroy_view(id);
}

RenderViewID RenderWorld::get_default_view_id() const
{
    return impl->default_view_id;
}

const RenderViewRegistry& RenderWorld::get_view_registry() const
{
    return impl->view_registry;
}

RenderViewRegistry& RenderWorld::get_view_registry()
{
    return impl->view_registry;
}

const RenderView* RenderWorld::get_view(RenderViewID id) const
{
    return impl->view_registry.get_view(id);
}

RenderView* RenderWorld::get_view(RenderViewID id)
{
    return impl->view_registry.get_view(id);
}

const RenderView& RenderWorld::get_view() const
{
    const RenderView* v = impl->view_registry.get_view(impl->default_view_id);
    assert(v != nullptr && "RenderWorld default view must always exist");
    return *v;
}

RenderView& RenderWorld::get_view()
{
    RenderView* v = impl->view_registry.get_view(impl->default_view_id);
    assert(v != nullptr && "RenderWorld default view must always exist");
    return *v;
}

CullResult RenderWorld::execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const
{
    return impl->execute_cull_query(desc, arena);
}

void RenderWorld::set_asset_server(AssetServer* in_ams)
{
    impl->asset_server = in_ams;
}

void RenderWorld::set_skinning_pass(SkinningPass* pass)
{
    impl->skinning_pass = pass;
}

const Vector<SkinningJob>& RenderWorld::get_skinning_jobs() const
{
    return impl->skinning_jobs;
}

void RenderWorld::set_taa_jitter(bool enabled)
{
    set_taa_jitter(impl->default_view_id, enabled);
}

void RenderWorld::set_taa_jitter(RenderViewID id, bool enabled)
{
    if (auto state = impl->view_registry.get_state(id)) {
        state->settings.taa_jitter_enabled = enabled;
    }
}

bool RenderWorld::is_taa_jitter_enabled() const
{
    return is_taa_jitter_enabled(impl->default_view_id);
}

bool RenderWorld::is_taa_jitter_enabled(RenderViewID id) const
{
    if (const auto state = impl->view_registry.get_state(id)) {
        return state->settings.taa_jitter_enabled;
    }
    return false;
}

void RenderWorld::reset_temporal_history()
{
    impl->reset_temporal_history();
}

void RenderWorld::reset_temporal_history(RenderViewID id)
{
    impl->reset_temporal_history(id);
}

void RenderWorld::invalidate_cache()
{
    impl->invalidate_cache();
}

void RenderWorld::set_validate_transform_sync(bool enabled)
{
    impl->validate_transform_sync = enabled;
}

bool RenderWorld::is_validate_transform_sync_enabled() const
{
    return impl->validate_transform_sync;
}

uint RenderWorld::get_last_extracted_entity_count() const
{
    return impl->last_extracted_entity_count;
}

uint RenderWorld::get_last_inspected_record_count() const
{
    return impl->last_records_inspected_count;
}

uint RenderWorld::get_last_lod_inspected_count() const
{
    return impl->last_lod_inspected_count;
}

void RenderWorld::register_material(AssetID guid, const MaterialAsset& mat)
{
    impl->registered_materials[guid] = mat;
    for (const auto& rec : impl->retained_meshes) {
        for (uint s = 0; s < rec.mesh_count; ++s) {
            if (scene.meshes[rec.mesh_first + s].material.guid == guid) {
                impl->dirty_asset_entities.insert(rec.entity);
                break;
            }
        }
    }
}

void RenderWorld::register_material(MaterialAssetHandle handle, const MaterialAsset& mat)
{
    register_material(handle.guid, mat);
}
