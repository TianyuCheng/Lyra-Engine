#include <Lyra/Scene/World.h>
#include <Lyra/Scene/OctTree.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Rendering/MeshLOD.h>
#include <Lyra/Utilities/Geometry.h>
#include <Lyra/Components/SDFVolume.h>
#include <Lyra/Components/Transform.h>
#include <Rendering/RenderWorldImpl.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Components/VolumeMedium.h>
#include <Lyra/Rendering/GeometryCache.h>
#include <Lyra/Components/GaussianSplat.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

RenderWorld::RenderWorld(GeometryCache& geometry_cache, AssetServer* ams)
    : impl(std::make_unique<Impl>(scene, view, geometry_cache, ams))
{
}

RenderWorld::~RenderWorld() = default;

RenderWorld::RenderWorld(RenderWorld&&) noexcept = default;

RenderWorld& RenderWorld::operator=(RenderWorld&&) noexcept = default;

void RenderWorld::extract(const World& ecs_world, const RendererCapabilities& capabilities, float delta_time)
{
    impl->extract(ecs_world, capabilities, delta_time);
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
    impl->taa_jitter_enabled = enabled;
}

bool RenderWorld::is_taa_jitter_enabled() const
{
    return impl->taa_jitter_enabled;
}

void RenderWorld::reset_temporal_history()
{
    impl->reset_temporal_history();
}

void RenderWorld::invalidate_cache()
{
    impl->invalidate_cache();
}

uint RenderWorld::get_last_extracted_entity_count() const
{
    return impl->last_extracted_entity_count;
}

void RenderWorld::register_material(AssetID guid, const MaterialAsset& mat)
{
    impl->registered_materials[guid] = mat;
}

void RenderWorld::register_material(MaterialAssetHandle handle, const MaterialAsset& mat)
{
    impl->registered_materials[handle.guid] = mat;
}
