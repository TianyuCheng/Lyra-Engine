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

void RenderWorld::set_material_texture_table(const MaterialTextureTable* table)
{
    if (impl->material_texture_table == table) {
        return;
    }
    impl->material_texture_table = table;
    for (uint i = 0; i < static_cast<uint>(impl->retained_meshes.size()); ++i) {
        auto& rec = impl->retained_meshes[i];
        if (rec.alive && !rec.dirty_material_queued) {
            rec.dirty_material_queued = true;
            impl->dirty_material_indices.push_back(i);
        }
    }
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

void RenderWorld::invalidate_mesh(AssetID mesh_guid)
{
    impl->invalidate_mesh(mesh_guid);
}

void RenderWorld::invalidate_material(AssetID material_guid)
{
    impl->invalidate_material(material_guid);
}

void RenderWorld::invalidate_texture(AssetID texture_guid)
{
    impl->invalidate_texture(texture_guid);
}

void RenderWorld::invalidate_material_shader(StringView shader_id)
{
    impl->invalidate_material_shader(shader_id);
}

void RenderWorld::set_editor_entity_hidden(Entity entity, bool hidden)
{
    impl->set_editor_entity_hidden(entity, hidden);
}

void RenderWorld::clear_editor_hidden_entities()
{
    impl->clear_editor_hidden_entities();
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

uint RenderWorld::get_last_invalidation_scanned_meshes() const
{
    return impl->last_invalidation_scanned_meshes;
}

void RenderWorld::register_material(AssetID guid, const MaterialAsset& mat)
{
    impl->registered_materials[guid] = mat;
    impl->index_material_deps(guid, mat);
    impl->dirty_material_guids.insert(guid);
}

void RenderWorld::register_material(MaterialAssetHandle handle, const MaterialAsset& mat)
{
    register_material(handle.guid, mat);
}

bool RenderWorld::set_material_param(AssetID guid, StringView key, const MaterialParamValue& value)
{
    auto it = impl->registered_materials.find(guid);
    if (it == impl->registered_materials.end()) {
        return false;
    }

    auto& mat = it->second;
    mat.set(key, value);

    // Keep transitional PBR fields mirrored for passes that still read MaterialParams directly.
    if (key == "base_color") {
        if (auto v = std::get_if<Vector4>(&value)) mat.base_color_factor = *v;
    } else if (key == "emissive") {
        if (auto v3 = std::get_if<Vector3>(&value)) {
            mat.emissive_factor = *v3;
        } else if (auto v4 = std::get_if<Vector4>(&value)) {
            mat.emissive_factor = Vector3(*v4);
        }
    } else if (key == "metallic") {
        if (auto v = std::get_if<float>(&value)) mat.metallic_factor = *v;
    } else if (key == "roughness") {
        if (auto v = std::get_if<float>(&value)) mat.roughness_factor = *v;
    } else if (key == "clear_coat") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_factor = *v;
    } else if (key == "clear_coat_roughness") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_roughness = *v;
    } else if (key == "occlusion") {
        if (auto v = std::get_if<float>(&value)) mat.occlusion_strength = *v;
    } else if (key == "alpha_cutoff") {
        if (auto v = std::get_if<float>(&value)) mat.alpha_cutoff = *v;
    } else if (key == "normal_scale") {
        if (auto v = std::get_if<float>(&value)) mat.normal_scale = *v;
    }

    impl->dirty_material_guids.insert(guid);
    return true;
}

bool RenderWorld::set_material_param(MaterialAssetHandle handle, StringView key, const MaterialParamValue& value)
{
    return set_material_param(handle.guid, key, value);
}

bool RenderWorld::set_material_texture(AssetID guid, StringView key, TextureAssetHandle texture)
{
    auto it = impl->registered_materials.find(guid);
    if (it == impl->registered_materials.end()) {
        return false;
    }
    it->second.set_texture(key, texture);
    impl->index_material_deps(guid, it->second);
    impl->dirty_material_guids.insert(guid);
    return true;
}

bool RenderWorld::set_material_texture(MaterialAssetHandle handle, StringView key, TextureAssetHandle texture)
{
    return set_material_texture(handle.guid, key, texture);
}
