#include <Lyra/Scene/World.h>
#include <Lyra/Scene/OctTree.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Scripting/Disabled.h>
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
#include <Lyra/Rendering/MaterialTextureTable.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>
#include <Lyra/Rendering/Passes/PathTracerTypes.h>

using namespace lyra;

static bool material_references_texture(const MaterialAsset& mat, AssetID texture_guid)
{
    if (texture_guid == 0) {
        return true;
    }
    if (mat.albedo_map.guid == texture_guid ||
        mat.normal_map.guid == texture_guid ||
        mat.metallic_roughness_map.guid == texture_guid ||
        mat.emissive_map.guid == texture_guid ||
        mat.occlusion_map.guid == texture_guid) {
        return true;
    }
    for (const auto& [_, handle] : mat.textures) {
        if (handle.guid == texture_guid) {
            return true;
        }
    }
    return false;
}

static Matrix4x4 get_entity_world_transform(const World& ecs_world, Entity entity)
{
    if (auto tw = ecs_world.registry.try_get<TransformWorld>(entity)) {
        if (auto tl = ecs_world.registry.try_get<TransformLocal>(entity)) {
            // fallback to TransformLocal if TransformWorld is still default identity and local has been modified
            if (tw->xform == Matrix4x4(1.0f) && (tl->position != Vector3(0.0f) || tl->rotation != Quaternion(1.0f, 0.0f, 0.0f, 0.0f) || tl->scale != Vector3(1.0f))) {
                Matrix4x4 t = glm::translate(Matrix4x4(1.0f), tl->position);
                Matrix4x4 r = glm::mat4_cast(tl->rotation);
                Matrix4x4 s = glm::scale(Matrix4x4(1.0f), tl->scale);
                return t * r * s;
            }
        }
        return tw->xform;
    }
    if (auto tl = ecs_world.registry.try_get<TransformLocal>(entity)) {
        Matrix4x4 t = glm::translate(Matrix4x4(1.0f), tl->position);
        Matrix4x4 r = glm::mat4_cast(tl->rotation);
        Matrix4x4 s = glm::scale(Matrix4x4(1.0f), tl->scale);
        return t * r * s;
    }
    return Matrix4x4(1.0f);
}

static float halton_sequence(uint index, uint base)
{
    float result = 0.0f;
    float f      = 1.0f;
    uint  i      = index;
    while (i > 0u) {
        f /= static_cast<float>(base);
        result += f * static_cast<float>(i % base);
        i /= base;
    }
    return result;
}

static Vector2 compute_taa_jitter_pixels(uint frame_index)
{
    const uint phase = (frame_index % 16u) + 1u;
    return Vector2(halton_sequence(phase, 2u) - 0.5f, halton_sequence(phase, 3u) - 0.5f);
}

void RenderWorld::Impl::unbind_world_observers()
{
    if (!bound_world_token.expired()) {
        for (auto& conn : ecs_connections) {
            conn.release();
        }
    }
    ecs_connections.clear();
    bound_world = nullptr;
    bound_world_token.reset();
}

void RenderWorld::Impl::invalidate_cache()
{
    release_ray_tracing_scene();
    retained_meshes.clear();
    entity_to_retained_idx.clear();
    retained_skinned_indices.clear();
    retained_multi_lod_indices.clear();
    mesh_octree.clear();
    out_of_bounds_mesh_entities.clear();
    dirty_asset_entities.clear();
    dirty_transform_indices.clear();
    dirty_lod_indices.clear();
    dirty_material_guids.clear();
    dirty_material_indices.clear();
    pending_params_pack_indices.clear();
    removed_mesh_entities.clear();
    moved_last_frame_indices.clear();
    clear_mesh_dependency_indices();
    scene.meshes.clear();
    scene.meshlets.clear();
    scene.bvh_instances.clear();
    needs_full_rebuild  = true;
    has_prev_lod_camera = false;
}

void RenderWorld::Impl::unindex_material_deps(AssetID mat_guid)
{
    if (mat_guid == 0) {
        return;
    }
    if (auto it = material_indexed_textures.find(mat_guid); it != material_indexed_textures.end()) {
        for (AssetID tex_guid : it->second) {
            if (auto tit = texture_to_materials.find(tex_guid); tit != texture_to_materials.end()) {
                tit->second.erase(mat_guid);
                if (tit->second.empty()) {
                    texture_to_materials.erase(tit);
                }
            }
        }
        material_indexed_textures.erase(it);
    }
    if (auto it = material_indexed_shader.find(mat_guid); it != material_indexed_shader.end()) {
        if (auto sit = shader_to_materials.find(it->second); sit != shader_to_materials.end()) {
            sit->second.erase(mat_guid);
            if (sit->second.empty()) {
                shader_to_materials.erase(sit);
            }
        }
        material_indexed_shader.erase(it);
    }
}

void RenderWorld::Impl::index_material_deps(AssetID mat_guid, const MaterialAsset& mat)
{
    if (mat_guid == 0) {
        return;
    }
    unindex_material_deps(mat_guid);

    HashSet<AssetID> tex_set;
    auto             add_tex = [&](const TextureAssetHandle& h) {
        if (h.valid()) {
            tex_set.insert(h.guid);
        }
    };
    add_tex(mat.albedo_map);
    add_tex(mat.normal_map);
    add_tex(mat.metallic_roughness_map);
    add_tex(mat.emissive_map);
    add_tex(mat.occlusion_map);
    for (const auto& [_, h] : mat.textures) {
        add_tex(h);
    }

    if (!tex_set.empty()) {
        Vector<AssetID> tex_list;
        tex_list.reserve(tex_set.size());
        for (AssetID tex_guid : tex_set) {
            tex_list.push_back(tex_guid);
            texture_to_materials[tex_guid].insert(mat_guid);
        }
        material_indexed_textures[mat_guid] = std::move(tex_list);
    }

    ShadingModelID model_id = 0;
    if (mat.matshader.valid()) {
        model_id = mat.matshader.guid;
    } else if (!mat.shader_id.empty()) {
        model_id = ShadingModelRegistry::resolve_id(mat.shader_id)
                       .value_or(ShadingModelRegistry::id_from_shader_id(mat.shader_id));
    }
    if (model_id != 0) {
        material_indexed_shader[mat_guid] = model_id;
        shader_to_materials[model_id].insert(mat_guid);
    }
}

void RenderWorld::Impl::unindex_retained_mesh_deps(uint rec_idx)
{
    if (auto it = rec_indexed_materials.find(rec_idx); it != rec_indexed_materials.end()) {
        for (AssetID mat_guid : it->second) {
            if (auto mit = material_to_meshes.find(mat_guid); mit != material_to_meshes.end()) {
                mit->second.erase(rec_idx);
                if (mit->second.empty()) {
                    material_to_meshes.erase(mit);
                }
            }
        }
        rec_indexed_materials.erase(it);
    }
    if (auto it = rec_indexed_shaders.find(rec_idx); it != rec_indexed_shaders.end()) {
        for (ShadingModelID sid : it->second) {
            if (auto sit = shader_to_meshes.find(sid); sit != shader_to_meshes.end()) {
                sit->second.erase(rec_idx);
                if (sit->second.empty()) {
                    shader_to_meshes.erase(sit);
                }
            }
        }
        rec_indexed_shaders.erase(it);
    }
    if (auto it = rec_indexed_mesh.find(rec_idx); it != rec_indexed_mesh.end()) {
        if (auto mit = mesh_to_retained.find(it->second); mit != mesh_to_retained.end()) {
            mit->second.erase(rec_idx);
            if (mit->second.empty()) {
                mesh_to_retained.erase(mit);
            }
        }
        rec_indexed_mesh.erase(it);
    }
}

void RenderWorld::Impl::index_retained_mesh_deps(uint rec_idx)
{
    unindex_retained_mesh_deps(rec_idx);
    if (rec_idx >= retained_meshes.size() || !retained_meshes[rec_idx].alive) {
        return;
    }

    const auto&             rec = retained_meshes[rec_idx];
    HashSet<AssetID>        mats;
    HashSet<ShadingModelID> shaders;

    if (rec.default_material.valid()) {
        mats.insert(rec.default_material.guid);
    }
    if (rec.default_model_id != 0) {
        shaders.insert(rec.default_model_id);
    }
    for (uint s = 0; s < rec.mesh_count; ++s) {
        const auto& prim = scene.meshes[rec.mesh_first + s];
        if (prim.material.valid()) {
            mats.insert(prim.material.guid);
        }
        if (prim.shading_model_id != 0) {
            shaders.insert(prim.shading_model_id);
        }
    }

    if (!mats.empty()) {
        Vector<AssetID> mat_list;
        mat_list.reserve(mats.size());
        for (AssetID mg : mats) {
            mat_list.push_back(mg);
            material_to_meshes[mg].insert(rec_idx);
        }
        rec_indexed_materials[rec_idx] = std::move(mat_list);
    }
    if (!shaders.empty()) {
        Vector<ShadingModelID> sh_list;
        sh_list.reserve(shaders.size());
        for (ShadingModelID sid : shaders) {
            sh_list.push_back(sid);
            shader_to_meshes[sid].insert(rec_idx);
        }
        rec_indexed_shaders[rec_idx] = std::move(sh_list);
    }

    AssetID mesh_guid = rec.resolved_mesh_guid != 0 ? rec.resolved_mesh_guid : rec.requested_mesh_guid;
    if (mesh_guid != 0) {
        rec_indexed_mesh[rec_idx] = mesh_guid;
        mesh_to_retained[mesh_guid].insert(rec_idx);
    }
}

void RenderWorld::Impl::clear_mesh_dependency_indices()
{
    material_to_meshes.clear();
    shader_to_meshes.clear();
    mesh_to_retained.clear();
    rec_indexed_materials.clear();
    rec_indexed_shaders.clear();
    rec_indexed_mesh.clear();
}

void RenderWorld::Impl::invalidate_mesh(AssetID mesh_guid)
{
    if (mesh_guid == 0) {
        invalidate_cache();
        return;
    }

    last_invalidation_scanned_meshes = 0;
    if (auto it = mesh_to_retained.find(mesh_guid); it != mesh_to_retained.end()) {
        Vector<uint> affected(it->second.begin(), it->second.end());
        for (uint rec_idx : affected) {
            if (rec_idx >= retained_meshes.size() || !retained_meshes[rec_idx].alive) {
                continue;
            }
            ++last_invalidation_scanned_meshes;
            auto& rec              = retained_meshes[rec_idx];
            rec.dirty_assets       = true;
            rec.geometry_entry     = nullptr;
            rec.resolved_mesh_guid = 0;
            dirty_asset_entities.insert(rec.entity);
            rt_dirty = true;
        }
        return;
    }

    for (auto& rec : retained_meshes) {
        if (!rec.alive) {
            continue;
        }
        ++last_invalidation_scanned_meshes;
        if (rec.resolved_mesh_guid == mesh_guid || rec.requested_mesh_guid == mesh_guid) {
            rec.dirty_assets       = true;
            rec.geometry_entry     = nullptr;
            rec.resolved_mesh_guid = 0;
            dirty_asset_entities.insert(rec.entity);
            rt_dirty = true;
        }
    }
}

void RenderWorld::Impl::invalidate_material(AssetID material_guid)
{
    if (material_guid == 0) {
        return;
    }

    if (asset_server) {
        if (auto loaded = asset_server->get_asset(MaterialAssetHandle(material_guid))) {
            registered_materials[material_guid] = *loaded;
            index_material_deps(material_guid, *loaded);
        } else {
            registered_materials.erase(material_guid);
            unindex_material_deps(material_guid);
        }
    }

    dirty_material_guids.insert(material_guid);
    rt_dirty = true;
}

void RenderWorld::Impl::invalidate_texture(AssetID texture_guid)
{
    last_invalidation_scanned_meshes = 0;

    // Wildcard invalidation (texture_guid == 0): queue all live retained meshes.
    if (texture_guid == 0) {
        for (const auto& [mat_guid, _] : registered_materials) {
            dirty_material_guids.insert(mat_guid);
        }
        for (uint i = 0; i < static_cast<uint>(retained_meshes.size()); ++i) {
            auto& rec = retained_meshes[i];
            if (!rec.alive) {
                continue;
            }
            ++last_invalidation_scanned_meshes;
            if (!rec.dirty_material_queued) {
                rec.dirty_material_queued = true;
                dirty_material_indices.push_back(i);
            }
        }
        return;
    }

    // Targeted O(dependents) invalidation via texture_to_materials -> material_to_meshes (S5).
    auto tex_it = texture_to_materials.find(texture_guid);
    if (tex_it == texture_to_materials.end()) {
        return;
    }

    Vector<AssetID> affected_mats(tex_it->second.begin(), tex_it->second.end());
    for (AssetID mat_guid : affected_mats) {
        dirty_material_guids.insert(mat_guid);
        if (auto mit = material_to_meshes.find(mat_guid); mit != material_to_meshes.end()) {
            for (uint rec_idx : mit->second) {
                if (rec_idx >= retained_meshes.size() || !retained_meshes[rec_idx].alive) {
                    continue;
                }
                auto& rec = retained_meshes[rec_idx];
                if (!rec.dirty_material_queued) {
                    ++last_invalidation_scanned_meshes;
                    rec.dirty_material_queued = true;
                    dirty_material_indices.push_back(rec_idx);
                }
            }
        }
    }
}

void RenderWorld::Impl::invalidate_material_shader(StringView shader_id)
{
    last_invalidation_scanned_meshes = 0;

    if (shader_id.empty()) {
        for (const auto& [mat_guid, _] : registered_materials) {
            dirty_material_guids.insert(mat_guid);
        }
        for (uint i = 0; i < static_cast<uint>(retained_meshes.size()); ++i) {
            auto& rec = retained_meshes[i];
            if (!rec.alive) {
                continue;
            }
            ++last_invalidation_scanned_meshes;
            if (!rec.dirty_material_queued) {
                rec.dirty_material_queued = true;
                dirty_material_indices.push_back(i);
            }
        }
        return;
    }

    ShadingModelID target_model = ShadingModelRegistry::resolve_id(shader_id)
                                      .value_or(ShadingModelRegistry::id_from_shader_id(shader_id));

    auto queue_mesh = [&](uint rec_idx) {
        if (rec_idx >= retained_meshes.size() || !retained_meshes[rec_idx].alive) {
            return;
        }
        auto& rec = retained_meshes[rec_idx];
        if (!rec.dirty_material_queued) {
            ++last_invalidation_scanned_meshes;
            rec.dirty_material_queued = true;
            dirty_material_indices.push_back(rec_idx);
        }
    };

    if (auto sit = shader_to_materials.find(target_model); sit != shader_to_materials.end()) {
        for (AssetID mat_guid : sit->second) {
            dirty_material_guids.insert(mat_guid);
            if (auto mit = material_to_meshes.find(mat_guid); mit != material_to_meshes.end()) {
                for (uint rec_idx : mit->second) {
                    queue_mesh(rec_idx);
                }
            }
        }
    }

    if (auto mit = shader_to_meshes.find(target_model); mit != shader_to_meshes.end()) {
        for (uint rec_idx : mit->second) {
            queue_mesh(rec_idx);
        }
    }
}

void RenderWorld::Impl::sync_octree_entity(Entity entity, const Bounds3D& world_bounds)
{
    if (mesh_octree.update(entity, world_bounds)) {
        out_of_bounds_mesh_entities.erase(entity);
        return;
    }
    if (mesh_octree.insert(entity, world_bounds)) {
        out_of_bounds_mesh_entities.erase(entity);
        return;
    }
    out_of_bounds_mesh_entities.insert(entity);
}

void RenderWorld::Impl::remove_octree_entity(Entity entity)
{
    mesh_octree.remove(entity);
    out_of_bounds_mesh_entities.erase(entity);
}

void RenderWorld::Impl::on_mesh_dirty(Registry& /*reg*/, Entity entity)
{
    removed_mesh_entities.erase(entity);
    dirty_asset_entities.insert(entity);
}

void RenderWorld::Impl::on_mesh_destroyed(Registry& /*reg*/, Entity entity)
{
    dirty_asset_entities.erase(entity);
    if (auto it = entity_to_retained_idx.find(entity); it != entity_to_retained_idx.end()) {
        auto& rec                  = retained_meshes[it->second];
        rec.dirty_transform_queued = false;
        rec.dirty_lod_queued       = false;
        rec.dirty_material_queued  = false;
        rec.pending_params_pack    = false;
    }
    removed_mesh_entities.insert(entity);
}

void RenderWorld::Impl::on_transform_dirty(Registry& /*reg*/, Entity entity)
{
    if (auto it = entity_to_retained_idx.find(entity); it != entity_to_retained_idx.end()) {
        auto& rec = retained_meshes[it->second];
        if (rec.alive && !rec.dirty_transform_queued) {
            rec.dirty_transform_queued = true;
            dirty_transform_indices.push_back(it->second);
        }
    }
}

void RenderWorld::Impl::set_editor_entity_hidden(Entity entity, bool hidden)
{
    if (entity == entt::null) {
        return;
    }
    if (hidden) {
        if (editor_hidden_entities.insert(entity).second) {
            dirty_asset_entities.erase(entity);
            if (entity_to_retained_idx.contains(entity)) {
                removed_mesh_entities.insert(entity);
            }
            rt_dirty = true;
        }
    } else {
        if (editor_hidden_entities.erase(entity) > 0) {
            removed_mesh_entities.erase(entity);
            dirty_asset_entities.insert(entity);
            rt_dirty = true;
        }
    }
}

void RenderWorld::Impl::clear_editor_hidden_entities()
{
    if (editor_hidden_entities.empty()) {
        return;
    }
    for (Entity entity : editor_hidden_entities) {
        removed_mesh_entities.erase(entity);
        dirty_asset_entities.insert(entity);
    }
    editor_hidden_entities.clear();
    rt_dirty = true;
}

void RenderWorld::Impl::bind_world_observers(const World& ecs_world)
{
    if (bound_world == &ecs_world && !bound_world_token.expired()) {
        return;
    }

    unbind_world_observers();
    invalidate_cache();

    bound_world       = &ecs_world;
    bound_world_token = ecs_world.lifetime_token;

    auto& reg = const_cast<Registry&>(ecs_world.registry);
    ecs_connections.push_back(reg.on_construct<Mesh>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_update<Mesh>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_destroy<Mesh>().connect<&RenderWorld::Impl::on_mesh_destroyed>(this));
    ecs_connections.push_back(reg.on_construct<Disabled<Mesh>>().connect<&RenderWorld::Impl::on_mesh_destroyed>(this));
    ecs_connections.push_back(reg.on_destroy<Disabled<Mesh>>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_construct<SkinnedMesh>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_update<SkinnedMesh>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_destroy<SkinnedMesh>().connect<&RenderWorld::Impl::on_mesh_destroyed>(this));
    ecs_connections.push_back(reg.on_construct<Disabled<SkinnedMesh>>().connect<&RenderWorld::Impl::on_mesh_destroyed>(this));
    ecs_connections.push_back(reg.on_destroy<Disabled<SkinnedMesh>>().connect<&RenderWorld::Impl::on_mesh_dirty>(this));
    ecs_connections.push_back(reg.on_construct<TransformLocal>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
    ecs_connections.push_back(reg.on_update<TransformLocal>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
    ecs_connections.push_back(reg.on_destroy<TransformLocal>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
    ecs_connections.push_back(reg.on_construct<TransformWorld>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
    ecs_connections.push_back(reg.on_update<TransformWorld>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
    ecs_connections.push_back(reg.on_destroy<TransformWorld>().connect<&RenderWorld::Impl::on_transform_dirty>(this));
}

void RenderWorld::Impl::reset_temporal_history()
{
    view_registry.reset_all_temporal_history();
    prev_entity_transforms.clear();
    scratch_entity_transforms.clear();
    for (auto& rec : retained_meshes) {
        rec.prev_xform = rec.world_xform;
    }
    moved_last_frame_indices.clear();
}

void RenderWorld::Impl::reset_temporal_history(RenderViewID id)
{
    view_registry.reset_temporal_history(id);
}

void RenderWorld::Impl::extract(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time)
{
    GPUExtent2D default_extent = {1280, 720};
    if (const auto default_view = view_registry.get_view(default_view_id)) {
        default_extent = default_view->render_extent;
    }

    extract_primary_view(default_view_id, ecs_world, default_extent);

    Optional<Vector3> lod_ref;
    if (const auto default_view = view_registry.get_view(default_view_id); default_view && default_view->is_valid()) {
        lod_ref = default_view->camera_position;
    }
    extract_scene(ecs_world, capabilities, time, lod_ref);
}

void RenderWorld::Impl::extract_scene(const World& ecs_world, const RendererCapabilities& capabilities, const FrameTimeContext& time, Optional<Vector3> lod_reference_position)
{
    // Clear only per-frame non-retained collections; meshes/meshlets/bvh_instances are updated incrementally.
    skinning_jobs.clear();
    scene.sdfs.clear();
    scene.volumes.clear();
    scene.gaussian_splats.clear();
    scene.directional_lights.clear();
    scene.local_lights.clear();
    scene.material_textures_table = (material_texture_table && material_texture_table->valid())
                                        ? material_texture_table->get_resource_table()
                                        : GPUResourceTable{};
    scene.environment_map         = {};
    scene.env_sh.fill(Vector4(0.0f));
    scene.clear_color = Vector4(0.18f, 0.18f, 0.20f, 1.0f);
    scene.time        = time;

    if (!lod_reference_position.has_value()) {
        if (const auto default_view = view_registry.get_view(default_view_id); default_view && default_view->is_valid()) {
            lod_reference_position = default_view->camera_position;
        }
    }

    extract_lights(ecs_world);
    extract_meshes(ecs_world, capabilities, lod_reference_position);
    extract_sdfs(ecs_world);
    extract_volumes(ecs_world);
    extract_gaussian_splats(ecs_world, capabilities);
    build_acceleration_structures(capabilities);
}

void RenderWorld::Impl::set_view_invalid(RenderViewState& state, GPUExtent2D extent, RenderViewStatus status)
{
    state.view                  = RenderView{};
    state.view.view_id          = state.id;
    state.view.render_extent    = extent;
    state.view.status           = (extent.width == 0 || extent.height == 0) ? RenderViewStatus::SUSPENDED : status;
    state.history.has_prev_view = false;
    state.history.last_extent   = extent;
}

void RenderWorld::Impl::extract_view_into_state(RenderViewState& state, const Camera& cam, const Matrix4x4& world_xform, GPUExtent2D extent, const CameraExposure* exposure)
{
    if (extent.width == 0 || extent.height == 0) {
        set_view_invalid(state, extent, RenderViewStatus::SUSPENDED);
        return;
    }

    if (state.history.last_extent.width > 0 && state.history.last_extent.height > 0 &&
        (state.history.last_extent.width != extent.width || state.history.last_extent.height != extent.height)) {
        state.history.has_prev_view = false;
    }
    state.history.last_extent = extent;

    Matrix4x4 proj = cam.projection;
    if (cam.aspect > 0.0f) {
        if (cam.type == ProjectionType::PERSPECTIVE) {
            proj = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);
        } else {
            float half_size = cam.size * 0.5f;
            proj            = glm::ortho(-half_size * cam.aspect, half_size * cam.aspect, -half_size, half_size, cam.near_plane, cam.far_plane);
        }
    }

    const Matrix4x4 inv_world_xform = glm::inverse(world_xform);
    const Matrix4x4 unjittered_vp   = proj * inv_world_xform;

    auto& out_view                                = state.view;
    out_view.view_id                              = state.id;
    out_view.status                               = RenderViewStatus::VALID;
    out_view.render_extent                        = extent;
    out_view.unjittered_view_projection           = unjittered_vp;
    out_view.prev_view_projection                 = state.history.has_prev_view ? state.history.prev_unjittered_view_projection : unjittered_vp;
    state.history.prev_unjittered_view_projection = unjittered_vp;
    state.history.has_prev_view                   = true;

    const Frustum frustum = Frustum::from_view_projection(unjittered_vp);
    for (uint i = 0; i < 6; ++i) {
        out_view.frustum_planes[i] = Vector4(frustum.planes[i].normal, frustum.planes[i].distance);
    }

    Matrix4x4 jittered_proj = proj;
    if (state.settings.taa_jitter_enabled) {
        const Vector2 jitter_px  = compute_taa_jitter_pixels(state.history.frame_index);
        const Vector2 jitter_ndc = Vector2(
            jitter_px.x * 2.0f / static_cast<float>(extent.width),
            jitter_px.y * 2.0f / static_cast<float>(extent.height));
        jittered_proj[2][0] += jitter_ndc.x;
        jittered_proj[2][1] += jitter_ndc.y;
        out_view.jitter_offset = jitter_px;
    } else {
        out_view.jitter_offset = Vector2(0.0f);
    }

    out_view.projection          = jittered_proj;
    out_view.view                = inv_world_xform;
    out_view.view_projection     = out_view.projection * out_view.view;
    out_view.inv_view            = world_xform;
    out_view.inv_projection      = glm::inverse(jittered_proj);
    out_view.inv_view_projection = glm::inverse(out_view.view_projection);
    out_view.camera_position     = Vector3(world_xform[3]);
    out_view.near_plane          = cam.near_plane;
    out_view.far_plane           = cam.far_plane;
    out_view.fov                 = cam.fov;
    out_view.frame_index         = state.history.frame_index++;

    if (exposure != nullptr) {
        out_view.exposure_scale = get_camera_exposure_scale(*exposure);
        out_view.ev100          = get_camera_ev100(*exposure);
    } else {
        out_view.exposure_scale = 1.0f / (1.2f * std::pow(2.0f, 13.0f));
        out_view.ev100          = 13.0f;
    }
}

void RenderWorld::Impl::extract_view(RenderViewID id, const World& ecs_world, Entity camera_entity, GPUExtent2D extent)
{
    auto state = view_registry.get_state(id);
    if (!state) {
        return;
    }

    if (camera_entity == entt::null || !ecs_world.registry.valid(camera_entity)) {
        set_view_invalid(*state, extent, RenderViewStatus::NO_CAMERA);
        return;
    }

    const auto cam = ecs_world.registry.try_get<Camera>(camera_entity);
    if (!cam) {
        set_view_invalid(*state, extent, RenderViewStatus::NO_CAMERA);
        return;
    }

    const Matrix4x4 world_xform = get_entity_world_transform(ecs_world, camera_entity);
    const auto      exposure    = ecs_world.registry.try_get<CameraExposure>(camera_entity);
    extract_view_into_state(*state, *cam, world_xform, extent, exposure);
}

void RenderWorld::Impl::extract_view(RenderViewID id, const Camera& cam, const Matrix4x4& world_xform, GPUExtent2D extent, const CameraExposure* exposure)
{
    auto state = view_registry.get_state(id);
    if (!state) {
        return;
    }
    extract_view_into_state(*state, cam, world_xform, extent, exposure);
}

void RenderWorld::Impl::extract_primary_view(RenderViewID id, const World& ecs_world, GPUExtent2D extent)
{
    auto state = view_registry.get_state(id);
    if (!state) {
        return;
    }

    Entity best_entity   = entt::null;
    int    best_priority = std::numeric_limits<int>::min();

    auto cam_view = ecs_world.registry.view<Camera>();
    for (auto entity : cam_view) {
        const auto& cam = cam_view.get<Camera>(entity);
        if (!cam.active) {
            continue;
        }
        if (best_entity == entt::null ||
            cam.priority > best_priority ||
            (cam.priority == best_priority && entt::to_integral(entity) < entt::to_integral(best_entity))) {
            best_entity   = entity;
            best_priority = cam.priority;
        }
    }

    if (best_entity != entt::null) {
        const auto&     cam         = cam_view.get<Camera>(best_entity);
        const Matrix4x4 world_xform = get_entity_world_transform(ecs_world, best_entity);
        const auto      exposure    = ecs_world.registry.try_get<CameraExposure>(best_entity);
        extract_view_into_state(*state, cam, world_xform, extent, exposure);
        return;
    }

    set_view_invalid(*state, extent, RenderViewStatus::NO_CAMERA);
}

void RenderWorld::Impl::extract_lights(const World& ecs_world)
{
    // directional lights
    auto dir_view = ecs_world.registry.view<DirectionalLight>();
    for (auto entity : dir_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<DirectionalLight>>(entity)) {
            continue;
        }
        auto& light = dir_view.get<DirectionalLight>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        auto l      = RenderLight{};
        l.type      = RenderLightType::DIRECTIONAL;
        Vector3 dir = Matrix3x3(world_xform) * light.direction;
        if (glm::length2(dir) > 1e-6f) {
            l.direction = glm::normalize(dir);
        } else {
            l.direction = Vector3(0.0f, -1.0f, 0.0f);
        }
        l.color     = light.color;
        l.intensity = light.intensity;

        if (!ecs_world.registry.any_of<Disabled<Sun>>(entity)) {
            if (auto sun = ecs_world.registry.try_get<Sun>(entity)) {
                l.angular_radius = sun->angular_radius;
                l.halo_size      = sun->halo_size;
                l.halo_falloff   = sun->halo_falloff;
                l.limb_darkening = sun->limb_darkening;
            }
        }

        scene.directional_lights.push_back(l);
    }

    auto sun_view = ecs_world.registry.view<Sun>(entt::exclude<DirectionalLight>);
    for (auto entity : sun_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<Sun>>(entity)) {
            continue;
        }
        auto& sun = sun_view.get<Sun>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        auto l      = RenderLight{};
        l.type      = RenderLightType::DIRECTIONAL;
        Vector3 dir = Matrix3x3(world_xform) * Vector3(0.0f, -1.0f, 0.0f);
        if (glm::length2(dir) > 1e-6f) {
            l.direction = glm::normalize(dir);
        } else {
            l.direction = Vector3(0.0f, -1.0f, 0.0f);
        }
        l.color          = Vector3(1.0f);
        l.intensity      = 110000.0f;
        l.angular_radius = sun.angular_radius;
        l.halo_size      = sun.halo_size;
        l.halo_falloff   = sun.halo_falloff;
        l.limb_darkening = sun.limb_darkening;
        scene.directional_lights.push_back(l);
    }

    // point lights
    auto point_view = ecs_world.registry.view<PointLight>();
    for (auto entity : point_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<PointLight>>(entity)) {
            continue;
        }
        auto& light = point_view.get<PointLight>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        auto l      = RenderLight{};
        l.type      = RenderLightType::POINT;
        l.position  = Vector3(world_xform[3]) + light.position;
        l.color     = light.color;
        l.intensity = light.intensity;
        l.range     = light.falloff;
        scene.local_lights.push_back(l);
    }

    // spot lights
    auto spot_view = ecs_world.registry.view<SpotLight>();
    for (auto entity : spot_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<SpotLight>>(entity)) {
            continue;
        }
        auto& light = spot_view.get<SpotLight>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        auto l             = RenderLight{};
        l.type             = RenderLightType::SPOT;
        l.position         = Vector3(world_xform[3]) + light.position;
        l.direction        = glm::normalize(Matrix3x3(world_xform) * light.direction);
        l.color            = light.color;
        l.intensity        = light.intensity;
        l.range            = light.falloff;
        l.spot_inner_angle = light.angle.x;
        l.spot_outer_angle = light.angle.y;
        scene.local_lights.push_back(l);
    }

    auto sky_view = ecs_world.registry.view<SkyLight>();
    for (auto entity : sky_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<SkyLight>>(entity)) {
            continue;
        }
        auto& sky               = sky_view.get<SkyLight>(entity);
        scene.ambient_intensity = sky.intensity;
        scene.ambient_color     = sky.color;
        scene.env_sh            = sky.sh9;
    }
}

void RenderWorld::Impl::extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities, Optional<Vector3> lod_reference_position)
{
    last_extracted_entity_count  = 0;
    last_records_inspected_count = 0;
    last_lod_inspected_count     = 0;
    bind_world_observers(ecs_world);

    if (capabilities.supported_primitives != cached_primitive_support) {
        cached_primitive_support = capabilities.supported_primitives;
        invalidate_cache();
    }

    // determine geometry forms required by the active renderer
    GeometryForms requested = GeometryForm::INDEXED;
    if (capabilities.supported_primitives.contains(PrimitiveSupport::MESHLET)) {
        requested |= GeometryForm::MESHLET;
    }
    if (capabilities.supported_primitives.contains(PrimitiveSupport::BVH) &&
        RHI::get_current_device().features.acceleration_structure) {
        requested |= GeometryForm::RAY_TRACING;
    }

    bool         needs_compaction = false;
    bool         has_dirty_assets = false;
    Vector<uint> dirty_indices;

    if (needs_full_rebuild) {
        retained_meshes.clear();
        entity_to_retained_idx.clear();
        retained_skinned_indices.clear();
        retained_multi_lod_indices.clear();
        mesh_octree.clear();
        out_of_bounds_mesh_entities.clear();
        scene.meshes.clear();
        scene.meshlets.clear();
        scene.bvh_instances.clear();
        dirty_asset_entities.clear();
        dirty_transform_indices.clear();
        dirty_lod_indices.clear();
        dirty_material_guids.clear();
        dirty_material_indices.clear();
        pending_params_pack_indices.clear();
        removed_mesh_entities.clear();
        moved_last_frame_indices.clear();

        auto enqueue_full = [&](Entity entity, bool is_skinned) {
            const uint idx                 = static_cast<uint>(retained_meshes.size());
            entity_to_retained_idx[entity] = idx;
            auto& rec                      = retained_meshes.emplace_back();
            rec.entity                     = entity;
            rec.is_skinned                 = is_skinned;
            rec.dirty_assets               = true;
            rec.dirty_transform            = true;
            rec.dirty_queued               = true;
            if (is_skinned) {
                retained_skinned_indices.push_back(idx);
            }
            dirty_indices.push_back(idx);
        };

        auto mesh_view = ecs_world.registry.view<Mesh>();
        for (auto entity : mesh_view) {
            if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<Mesh>>(entity)) {
                continue;
            }
            enqueue_full(entity, false);
        }

        auto skinned_view = ecs_world.registry.view<SkinnedMesh>();
        for (auto entity : skinned_view) {
            if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<SkinnedMesh>>(entity)) {
                continue;
            }
            if (!entity_to_retained_idx.contains(entity)) {
                enqueue_full(entity, true);
            }
        }

        has_dirty_assets   = !dirty_indices.empty();
        needs_full_rebuild = false;
    } else {
        // 1. Sync prev_transform for entities that moved last frame and did not move again this frame.
        for (uint rec_idx : moved_last_frame_indices) {
            if (rec_idx >= retained_meshes.size()) {
                continue;
            }
            auto& rec = retained_meshes[rec_idx];
            if (!rec.alive || rec.dirty_transform_queued) {
                continue;
            }
            if (rec.prev_xform != rec.world_xform) {
                rec.prev_xform = rec.world_xform;
                for (uint s = 0; s < rec.mesh_count; ++s) {
                    scene.meshes[rec.mesh_first + s].prev_transform = rec.world_xform;
                }
                for (uint s = 0; s < rec.meshlet_count; ++s) {
                    scene.meshlets[rec.meshlet_first + s].prev_transform = rec.world_xform;
                }
            }
        }
        moved_last_frame_indices.clear();

        // 2a. Optional transform consistency check scan (disabled by default; writers notify via patch/observer).
        if (validate_transform_sync) {
            const uint rec_count = static_cast<uint>(retained_meshes.size());
            for (uint rec_idx = 0; rec_idx < rec_count; ++rec_idx) {
                auto& rec = retained_meshes[rec_idx];
                if (!rec.alive) {
                    continue;
                }
                last_records_inspected_count++;
                bool xform_changed = false;
                if (auto tl = ecs_world.registry.try_get<TransformLocal>(rec.entity)) {
                    if (tl->flags.contains(TransformFlag::WORLD_DIRTY) ||
                        tl->flags.contains(TransformFlag::LOCAL_DIRTY) ||
                        tl->position != rec.cached_local_pos ||
                        tl->rotation != rec.cached_local_rot ||
                        tl->scale != rec.cached_local_scale) {
                        xform_changed = true;
                    }
                }
                if (!xform_changed) {
                    if (auto tw = ecs_world.registry.try_get<TransformWorld>(rec.entity)) {
                        if (tw->xform != Matrix4x4(1.0f) && tw->xform != rec.world_xform) {
                            xform_changed = true;
                        }
                    }
                }
                if (xform_changed && !rec.dirty_transform_queued) {
                    rec.dirty_transform_queued = true;
                    dirty_transform_indices.push_back(rec_idx);
                }
            }
        }

        // 2b. Separate camera-dependent LOD re-evaluation: only inspect multi-LOD records when camera moved.
        const bool camera_moved_for_lod =
            lod_reference_position.has_value() &&
            (!has_prev_lod_camera || glm::length2(*lod_reference_position - prev_lod_camera_pos) > 1e-4f);

        if (camera_moved_for_lod && !retained_multi_lod_indices.empty()) {
            const RenderView* default_v = view_registry.get_view(default_view_id);
            const RenderView  fallback_v{};
            const RenderView& lod_view = default_v ? *default_v : fallback_v;

            for (uint rec_idx : retained_multi_lod_indices) {
                auto& rec = retained_meshes[rec_idx];
                if (!rec.alive || !rec.geometry_entry || rec.geometry_entry->lods.size() <= 1) {
                    continue;
                }
                last_lod_inspected_count++;
                last_records_inspected_count++;
                const uint new_lod = MeshLODSelector::select(*rec.geometry_entry, rec.world_bounds, lod_view);
                if (new_lod != rec.selected_lod && !rec.dirty_lod_queued) {
                    rec.dirty_lod_queued = true;
                    dirty_lod_indices.push_back(rec_idx);
                }
            }
        }

        // 2c. Resolve pending material updates via reverse material_to_meshes index (S5).
        if (!dirty_material_guids.empty()) {
            for (AssetID mat_guid : dirty_material_guids) {
                if (auto mit = material_to_meshes.find(mat_guid); mit != material_to_meshes.end()) {
                    for (uint rec_idx : mit->second) {
                        if (rec_idx >= retained_meshes.size()) {
                            continue;
                        }
                        auto& rec = retained_meshes[rec_idx];
                        if (!rec.alive || rec.dirty_material_queued) {
                            continue;
                        }
                        rec.dirty_material_queued = true;
                        dirty_material_indices.push_back(rec_idx);
                    }
                }
            }
            dirty_material_guids.clear();
        }

        if (!pending_params_pack_indices.empty()) {
            Vector<uint> still_pending;
            still_pending.reserve(pending_params_pack_indices.size());
            for (uint rec_idx : pending_params_pack_indices) {
                if (rec_idx >= retained_meshes.size()) {
                    continue;
                }
                auto& rec = retained_meshes[rec_idx];
                if (!rec.alive || !rec.pending_params_pack) {
                    continue;
                }
                bool any_ready = false;
                if (rec.default_model_id != 0) {
                    if (auto info = ShadingModelRegistry::get_model(rec.default_model_id); info && !info->params.empty()) {
                        any_ready = true;
                    }
                }
                if (!any_ready) {
                    for (uint s = 0; s < rec.mesh_count; ++s) {
                        const ShadingModelID mid = scene.meshes[rec.mesh_first + s].shading_model_id;
                        if (mid != 0) {
                            if (auto info = ShadingModelRegistry::get_model(mid); info && !info->params.empty()) {
                                any_ready = true;
                                break;
                            }
                        }
                    }
                }
                if (any_ready) {
                    rec.pending_params_pack = false;
                    if (!rec.dirty_material_queued) {
                        rec.dirty_material_queued = true;
                        dirty_material_indices.push_back(rec_idx);
                    }
                } else {
                    still_pending.push_back(rec_idx);
                }
            }
            pending_params_pack_indices = std::move(still_pending);
        }

        // 3. Mark removed entities for compaction.
        for (Entity e : removed_mesh_entities) {
            remove_octree_entity(e);
            if (auto it = entity_to_retained_idx.find(e); it != entity_to_retained_idx.end()) {
                unindex_retained_mesh_deps(it->second);
                auto& rec                  = retained_meshes[it->second];
                rec.alive                  = false;
                rec.geometry_entry         = nullptr;
                rec.resolved_mesh_guid     = 0;
                rec.dirty_queued           = false;
                rec.dirty_transform_queued = false;
                rec.dirty_lod_queued       = false;
                rec.dirty_material_queued  = false;
                rec.pending_params_pack    = false;
                entity_to_retained_idx.erase(it);
                needs_compaction = true;
            }
        }
        removed_mesh_entities.clear();

        // 4. Merge dirty_asset_entities, dirty_transform_indices, dirty_lod_indices, and dirty_material_indices into dirty_indices.
        dirty_indices.reserve(dirty_asset_entities.size() + dirty_transform_indices.size() + dirty_lod_indices.size() + dirty_material_indices.size());

        auto queue_record_idx = [&](uint idx, bool mark_assets, bool mark_xform, bool mark_lod, bool mark_material) {
            auto& rec = retained_meshes[idx];
            if (!rec.alive) {
                return;
            }
            if (!rec.dirty_queued) {
                rec.dirty_queued = true;
                dirty_indices.push_back(idx);
            }
            rec.dirty_assets |= mark_assets;
            rec.dirty_transform |= mark_xform;
            rec.dirty_lod |= mark_lod;
            rec.dirty_material |= mark_material;
            has_dirty_assets |= mark_assets || !rec.geometry_entry;
        };

        for (Entity e : dirty_asset_entities) {
            if (!ecs_world.registry.valid(e) || is_entity_editor_hidden(e)) {
                continue;
            }
            const bool has_mesh    = ecs_world.registry.any_of<Mesh>(e) && !ecs_world.registry.any_of<Disabled<Mesh>>(e);
            const bool has_skinned = ecs_world.registry.any_of<SkinnedMesh>(e) && !ecs_world.registry.any_of<Disabled<SkinnedMesh>>(e);
            if (!has_mesh && !has_skinned) {
                continue;
            }
            if (auto it = entity_to_retained_idx.find(e); it != entity_to_retained_idx.end()) {
                queue_record_idx(it->second, true, true, false, false);
            } else {
                const uint idx            = static_cast<uint>(retained_meshes.size());
                entity_to_retained_idx[e] = idx;
                auto& rec                 = retained_meshes.emplace_back();
                rec.entity                = e;
                rec.is_skinned            = has_skinned && !has_mesh;
                rec.dirty_assets          = true;
                rec.dirty_transform       = true;
                rec.dirty_lod             = false;
                rec.dirty_material        = false;
                rec.dirty_queued          = true;
                if (rec.is_skinned) {
                    retained_skinned_indices.push_back(idx);
                }
                dirty_indices.push_back(idx);
                has_dirty_assets = true;
            }
        }
        for (uint rec_idx : dirty_transform_indices) {
            if (rec_idx >= retained_meshes.size()) {
                continue;
            }
            auto& rec                  = retained_meshes[rec_idx];
            rec.dirty_transform_queued = false;
            if (!rec.alive) {
                continue;
            }
            queue_record_idx(rec_idx, false, true, false, false);
        }
        for (uint rec_idx : dirty_lod_indices) {
            if (rec_idx >= retained_meshes.size()) {
                continue;
            }
            auto& rec            = retained_meshes[rec_idx];
            rec.dirty_lod_queued = false;
            if (!rec.alive) {
                continue;
            }
            queue_record_idx(rec_idx, false, false, true, false);
        }
        for (uint rec_idx : dirty_material_indices) {
            if (rec_idx >= retained_meshes.size()) {
                continue;
            }
            auto& rec                 = retained_meshes[rec_idx];
            rec.dirty_material_queued = false;
            if (!rec.alive) {
                continue;
            }
            queue_record_idx(rec_idx, false, false, false, true);
        }
        last_records_inspected_count += static_cast<uint>(dirty_indices.size());
        dirty_asset_entities.clear();
        dirty_transform_indices.clear();
        dirty_lod_indices.clear();
        dirty_material_indices.clear();
    }

    struct ResolvedMaterial
    {
        ShadingModelID   model_id            = 0;
        MaterialParams   params              = {};
        CustomPipelineID pipe                = CustomPipelineID::standard();
        Vector<uint8_t>  packed_params       = {};
        bool             params_pack_pending = false;
    };

    auto resolve_material = [&](MaterialAssetHandle handle) -> ResolvedMaterial {
        ResolvedMaterial res{};

        if (handle.valid()) {
            const MaterialAsset*     mat_ptr = nullptr;
            Ref<const MaterialAsset> mat_pin;

            auto it = registered_materials.find(handle.guid);
            if (it != registered_materials.end()) {
                mat_ptr = &it->second;
            } else if (auto proc_mat = find_procedural_material(handle.guid)) {
                mat_ptr = proc_mat;
            } else if (asset_server) {
                mat_pin = asset_server->get_asset(handle);
                if (!mat_pin) {
                    (void)asset_server->load_asset<MaterialAsset>(handle.guid);
                    mat_pin = asset_server->get_asset(handle);
                }
                mat_ptr = mat_pin.get();
                if (mat_ptr && !material_indexed_textures.contains(handle.guid) && !material_indexed_shader.contains(handle.guid)) {
                    index_material_deps(handle.guid, *mat_ptr);
                }
            }

            if (mat_ptr) {
                if (mat_ptr->matshader.valid()) {
                    res.model_id = mat_ptr->matshader.guid;
                } else if (auto resolved = ShadingModelRegistry::resolve_id(mat_ptr->shader_id)) {
                    res.model_id = *resolved;
                }
                res.params.base_color           = mat_ptr->get<Vector4>("base_color", mat_ptr->base_color_factor);
                res.params.roughness            = mat_ptr->get<float>("roughness", mat_ptr->roughness_factor);
                res.params.metallic             = mat_ptr->get<float>("metallic", mat_ptr->metallic_factor);
                res.params.clear_coat           = mat_ptr->get<float>("clear_coat", mat_ptr->clear_coat_factor);
                res.params.clear_coat_roughness = mat_ptr->get<float>("clear_coat_roughness", mat_ptr->clear_coat_roughness);
                if (auto em_it = mat_ptr->params.find("emissive"); em_it != mat_ptr->params.end()) {
                    if (auto v4 = std::get_if<Vector4>(&em_it->second)) {
                        res.params.emissive = *v4;
                    } else if (auto v3 = std::get_if<Vector3>(&em_it->second)) {
                        res.params.emissive = Vector4(*v3, 1.0f);
                    } else {
                        res.params.emissive = Vector4(mat_ptr->emissive_factor, 1.0f);
                    }
                } else {
                    res.params.emissive = Vector4(mat_ptr->emissive_factor, 1.0f);
                }
                res.params.custom_data  = mat_ptr->custom_data;
                res.params.alpha_cutoff = mat_ptr->get<float>("alpha_cutoff", mat_ptr->alpha_cutoff);

                if (res.model_id != 0) {
                    if (auto model_info = ShadingModelRegistry::get_model(res.model_id)) {
                        if (!model_info->params.empty()) {
                            res.packed_params = MaterialShaderCompiler::pack_params(*mat_ptr, *model_info, material_texture_table);
                        } else {
                            res.params_pack_pending = true;
                        }
                    }
                }
            }
        }
        return res;
    };

    auto track_pending_pack = [&](uint rec_idx, RetainedMeshRecord& rec, bool pending) {
        if (pending && !rec.pending_params_pack) {
            rec.pending_params_pack = true;
            pending_params_pack_indices.push_back(rec_idx);
        }
    };

    auto patch_record_materials = [&](uint rec_idx, RetainedMeshRecord& rec) {
        auto default_res          = resolve_material(rec.default_material);
        rec.default_model_id      = default_res.model_id;
        rec.default_params        = default_res.params;
        rec.default_pipe          = default_res.pipe;
        rec.default_packed_params = std::move(default_res.packed_params);

        bool any_pending        = default_res.params_pack_pending;
        bool mat_params_changed = false;

        for (uint s = 0; s < rec.mesh_count; ++s) {
            auto& prim = scene.meshes[rec.mesh_first + s];
            if (prim.material.valid() && prim.material != rec.default_material) {
                auto surf_res = resolve_material(prim.material);
                any_pending |= surf_res.params_pack_pending;
                if (std::memcmp(&prim.material_params, &surf_res.params, sizeof(MaterialParams)) != 0) {
                    mat_params_changed = true;
                }
                prim.shading_model_id   = surf_res.model_id;
                prim.material_params    = surf_res.params;
                prim.packed_params      = std::move(surf_res.packed_params);
                prim.custom_pipeline_id = surf_res.pipe;
            } else {
                if (std::memcmp(&prim.material_params, &rec.default_params, sizeof(MaterialParams)) != 0) {
                    mat_params_changed = true;
                }
                prim.shading_model_id   = rec.default_model_id;
                prim.material_params    = rec.default_params;
                prim.packed_params      = rec.default_packed_params;
                prim.custom_pipeline_id = rec.default_pipe;
            }
        }

        for (uint s = 0; s < rec.meshlet_count; ++s) {
            auto& prim              = scene.meshlets[rec.meshlet_first + s];
            prim.shading_model_id   = rec.default_model_id;
            prim.material_params    = rec.default_params;
            prim.packed_params      = rec.default_packed_params;
            prim.custom_pipeline_id = rec.default_pipe;
        }

        track_pending_pack(rec_idx, rec, any_pending);
        index_retained_mesh_deps(rec_idx);
        if (mat_params_changed && rec.bvh_count > 0) {
            rt_dirty = true;
        }
    };

    // 5. Batch all first-use geometry uploads for dirty entities into one shared upload pass.
    bool upload_batch_ok = true;
    if (has_dirty_assets) {
        HashSet<MeshAssetHandle> batched_mesh_handles;
        geometry_cache.begin_upload_batch();
        for (uint rec_idx : dirty_indices) {
            auto& rec = retained_meshes[rec_idx];
            if (!rec.alive || (!rec.dirty_assets && rec.geometry_entry)) {
                continue;
            }
            const Entity entity = rec.entity;

            MeshAssetHandle mesh_handle     = {};
            GeometryForms   preferred_forms = GeometryForm::INDEXED;
            if (auto mesh_comp = ecs_world.registry.try_get<Mesh>(entity)) {
                mesh_handle     = mesh_comp->mesh;
                preferred_forms = mesh_comp->preferred_forms;
            } else if (auto sk_comp = ecs_world.registry.try_get<SkinnedMesh>(entity)) {
                mesh_handle     = sk_comp->mesh;
                preferred_forms = sk_comp->preferred_forms;
            }
            if (!mesh_handle.valid() || !batched_mesh_handles.insert(mesh_handle).second) {
                continue;
            }

            const auto               needed = (requested | preferred_forms);
            const MeshGeometryEntry* entry  = geometry_cache.get(mesh_handle);
            if (!entry || (entry->loaded_forms & needed) != needed) {
                if (const auto proc = find_procedural_mesh(mesh_handle.guid)) {
                    geometry_cache.acquire(mesh_handle, *proc, needed);
                } else if (asset_server) {
                    if (rec.requested_mesh_guid != 0 && rec.requested_mesh_guid != mesh_handle.guid) {
                        asset_server->unload_asset(MeshAssetHandle(rec.requested_mesh_guid));
                        rec.requested_mesh_guid = 0;
                    }
                    auto mesh_asset = asset_server->get_asset(mesh_handle);
                    if (!mesh_asset && rec.requested_mesh_guid != mesh_handle.guid) {
                        if (auto req = asset_server->load_asset<MeshAsset>(mesh_handle.guid)) {
                            rec.requested_mesh_guid = req->guid;
                        }
                        mesh_asset = asset_server->get_asset(mesh_handle);
                    }
                    if (mesh_asset) {
                        geometry_cache.acquire(mesh_handle, *mesh_asset, needed);
                    }
                }
            }
        }
        upload_batch_ok = geometry_cache.end_upload_batch();
    }

    // Incrementally update only dirty entities.
    Vector<Entity> pending_mesh_entities;
    for (uint rec_idx : dirty_indices) {
        auto& rec        = retained_meshes[rec_idx];
        rec.dirty_queued = false;
        if (!rec.alive) {
            continue;
        }
        const Entity entity = rec.entity;

        // Fast path A: material-only update (works for both single-LOD and multi-LOD records).
        // Patches shading_model_id, material_params, and packed_params in-place without touching geometry or octree.
        if (!rec.dirty_assets && !rec.dirty_lod && !rec.dirty_transform && rec.dirty_material &&
            rec.geometry_entry && (rec.mesh_count > 0 || rec.meshlet_count > 0)) {
            last_extracted_entity_count++;
            patch_record_materials(rec_idx, rec);
            rec.dirty_material = false;
            continue;
        }

        // Fast path B: transform-only (or transform + material) update on an already-resolved single-LOD record.
        // Avoids re-fetching Mesh/SkinnedMesh components, LOD resolution, and full primitive rewrites.
        if (!rec.dirty_assets && !rec.dirty_lod && rec.dirty_transform &&
            rec.geometry_entry && rec.geometry_entry->lods.size() == 1 &&
            (rec.mesh_count > 0 || rec.meshlet_count > 0 || rec.bvh_count > 0)) {
            last_extracted_entity_count++;

            const Matrix4x4 new_world_xform = get_entity_world_transform(ecs_world, entity);
            rec.prev_xform                  = rec.world_xform;
            const bool moved                = (rec.world_xform != new_world_xform);
            rt_dirty |= moved;
            rec.world_xform = new_world_xform;
            if (auto tl = ecs_world.registry.try_get<TransformLocal>(entity)) {
                rec.cached_local_pos   = tl->position;
                rec.cached_local_rot   = tl->rotation;
                rec.cached_local_scale = tl->scale;
            }
            if (moved) {
                moved_last_frame_indices.push_back(rec_idx);
            }

            const MeshGeometryEntry* entry = rec.geometry_entry;
            rec.world_bounds               = entry->local_bounds.transformed(rec.world_xform);
            sync_octree_entity(entity, rec.world_bounds);

            const auto& sel_lod = entry->lods[rec.selected_lod];
            if (rec.mesh_count > 0) {
                if (sel_lod.surfaces.empty()) {
                    auto& prim          = scene.meshes[rec.mesh_first];
                    prim.transform      = rec.world_xform;
                    prim.prev_transform = rec.prev_xform;
                    prim.world_bounds   = rec.world_bounds;
                } else {
                    for (uint s_idx = 0; s_idx < rec.mesh_count; ++s_idx) {
                        const auto& surf    = sel_lod.surfaces[s_idx];
                        auto&       prim    = scene.meshes[rec.mesh_first + s_idx];
                        prim.transform      = rec.world_xform;
                        prim.prev_transform = rec.prev_xform;
                        prim.world_bounds   = Bounds3D(surf.min_bounds, surf.max_bounds).transformed(rec.world_xform);
                    }
                }
            }
            for (uint s_idx = 0; s_idx < rec.meshlet_count; ++s_idx) {
                auto& prim          = scene.meshlets[rec.meshlet_first + s_idx];
                prim.transform      = rec.world_xform;
                prim.prev_transform = rec.prev_xform;
                prim.world_bounds   = rec.world_bounds;
            }
            for (uint s_idx = 0; s_idx < rec.bvh_count; ++s_idx) {
                auto& prim        = scene.bvh_instances[rec.bvh_first + s_idx];
                prim.transform    = rec.world_xform;
                prim.world_bounds = rec.world_bounds;
            }

            if (rec.dirty_material) {
                patch_record_materials(rec_idx, rec);
                rec.dirty_material = false;
            }

            rec.dirty_transform = false;
            continue;
        }

        MeshAssetHandle     mesh_handle     = {};
        MaterialAssetHandle mat_handle      = {};
        GeometryForms       preferred_forms = GeometryForm::INDEXED;
        bool                cast_shadows    = true;
        const SkinnedMesh*  skinned_comp    = nullptr;

        const bool         hidden_in_editor = is_entity_editor_hidden(entity);
        const Mesh*        active_mesh      = (!hidden_in_editor && !ecs_world.registry.any_of<Disabled<Mesh>>(entity))
                                                  ? ecs_world.registry.try_get<Mesh>(entity)
                                                  : nullptr;
        const SkinnedMesh* active_sk        = (!hidden_in_editor && !ecs_world.registry.any_of<Disabled<SkinnedMesh>>(entity))
                                                  ? ecs_world.registry.try_get<SkinnedMesh>(entity)
                                                  : nullptr;

        if (active_mesh) {
            mesh_handle     = active_mesh->mesh;
            mat_handle      = active_mesh->material;
            preferred_forms = active_mesh->preferred_forms;
            cast_shadows    = active_mesh->cast_shadows;
            rec.is_skinned  = false;
        } else if (active_sk) {
            mesh_handle     = active_sk->mesh;
            mat_handle      = active_sk->material;
            preferred_forms = active_sk->preferred_forms;
            cast_shadows    = true;
            skinned_comp    = active_sk;
            rec.is_skinned  = true;
        } else {
            if (asset_server && rec.requested_mesh_guid != 0) {
                asset_server->unload_asset(MeshAssetHandle(rec.requested_mesh_guid));
                rec.requested_mesh_guid = 0;
            }
            remove_octree_entity(entity);
            rec.geometry_entry     = nullptr;
            rec.resolved_mesh_guid = 0;
            rec.alive              = false;
            needs_compaction       = true;
            entity_to_retained_idx.erase(entity);
            continue;
        }

        if (!mesh_handle.valid()) {
            if (asset_server && rec.requested_mesh_guid != 0) {
                asset_server->unload_asset(MeshAssetHandle(rec.requested_mesh_guid));
                rec.requested_mesh_guid = 0;
            }
            remove_octree_entity(entity);
            if (rec.mesh_count > 0 || rec.meshlet_count > 0 || rec.bvh_count > 0) {
                needs_compaction = true;
            }
            rec.geometry_entry     = nullptr;
            rec.resolved_mesh_guid = 0;
            rec.mesh_count         = 0;
            rec.meshlet_count      = 0;
            rec.bvh_count          = 0;
            rec.dirty_assets       = false;
            rec.dirty_transform    = false;
            rec.dirty_lod          = false;
            continue;
        }

        last_extracted_entity_count++;

        // Update transform & prev_transform only when transform/assets are dirty (not on LOD-only updates).
        if (rec.dirty_transform) {
            const Matrix4x4 new_world_xform = get_entity_world_transform(ecs_world, entity);
            if (rec.mesh_count == 0 && rec.meshlet_count == 0 && rec.bvh_count == 0) {
                rec.prev_xform = new_world_xform;
            } else {
                rec.prev_xform = rec.world_xform;
            }
            rt_dirty |= rec.dirty_assets || rec.world_xform != new_world_xform;
            rec.world_xform = new_world_xform;
            if (auto tl = ecs_world.registry.try_get<TransformLocal>(entity)) {
                rec.cached_local_pos   = tl->position;
                rec.cached_local_rot   = tl->rotation;
                rec.cached_local_scale = tl->scale;
            }
            if (rec.world_xform != rec.prev_xform) {
                moved_last_frame_indices.push_back(rec_idx);
            }
        }
        rec.cast_shadows = cast_shadows;

        // Resolve geometry & default material only when assets/materials are dirty or unresolved.
        // Geometry was already batched and flushed above.
        bool any_params_pending = false;
        if (rec.dirty_assets || rec.dirty_material || !rec.geometry_entry) {
            const MeshGeometryEntry* entry = geometry_cache.get(mesh_handle);
            rec.geometry_entry             = entry;
            rec.resolved_mesh_guid         = entry ? mesh_handle.guid : 0;
            rec.default_material           = mat_handle;
            if (entry) {
                rec.local_bounds = entry->local_bounds;
            }
            auto default_res          = resolve_material(mat_handle);
            rec.default_model_id      = default_res.model_id;
            rec.default_params        = default_res.params;
            rec.default_pipe          = default_res.pipe;
            rec.default_packed_params = std::move(default_res.packed_params);
            any_params_pending |= default_res.params_pack_pending;
        }

        const MeshGeometryEntry* entry = rec.geometry_entry;
        const bool               needs_retry =
            !upload_batch_ok && entry &&
            (!entry->loaded_forms.contains(GeometryForm::INDEXED) ||
                (requested.contains(GeometryForm::MESHLET) && !entry->loaded_forms.contains(GeometryForm::MESHLET)));
        if (!entry || entry->lods.empty() || needs_retry) {
            remove_octree_entity(entity);
            if (rec.mesh_count > 0 || rec.meshlet_count > 0 || rec.bvh_count > 0) {
                needs_compaction = true;
            }
            rec.mesh_count      = 0;
            rec.meshlet_count   = 0;
            rec.bvh_count       = 0;
            bool mesh_pending   = needs_retry || (asset_server && mesh_handle.valid() && !find_procedural_mesh(mesh_handle.guid) && rec.requested_mesh_guid == mesh_handle.guid);
            rec.dirty_assets    = mesh_pending;
            rec.dirty_transform = false;
            if (mesh_pending) {
                pending_mesh_entities.push_back(entity);
            }
            continue;
        }

        if (entry->lods.size() > 1 && !rec.in_multi_lod_list) {
            retained_multi_lod_indices.push_back(rec_idx);
            rec.in_multi_lod_list = true;
        }

        rec.world_bounds = entry->local_bounds.transformed(rec.world_xform);
        sync_octree_entity(entity, rec.world_bounds);
        const RenderView* default_v = view_registry.get_view(default_view_id);
        const RenderView  fallback_v{};
        const RenderView& lod_view = default_v ? *default_v : fallback_v;
        const uint        lod      = MeshLODSelector::select(*entry, rec.world_bounds, lod_view);
        rt_dirty |= lod != rec.selected_lod;
        rec.selected_lod    = lod;
        const auto& sel_lod = entry->lods[rec.selected_lod];
        const uint  ent_id  = static_cast<uint>(entt::to_integral(entity));

        // 1. Indexed trimesh primitives (patch in-place if count unchanged)
        if (capabilities.supported_primitives.contains(PrimitiveSupport::MESH) && sel_lod.indexed.has_value()) {
            const uint new_count = sel_lod.surfaces.empty() ? 1u : static_cast<uint>(sel_lod.surfaces.size());
            if (new_count != rec.mesh_count) {
                if (rec.mesh_count > 0) {
                    needs_compaction = true;
                }
                rec.mesh_first = static_cast<uint>(scene.meshes.size());
                rec.mesh_count = new_count;
                scene.meshes.resize(rec.mesh_first + new_count);
            }

            const auto& geom = *sel_lod.indexed;
            if (sel_lod.surfaces.empty()) {
                auto& prim              = scene.meshes[rec.mesh_first];
                prim                    = MeshPrimitive{};
                prim.geometry           = geom;
                prim.first_index        = 0;
                prim.index_count        = geom.index_count;
                prim.material           = rec.default_material;
                prim.transform          = rec.world_xform;
                prim.prev_transform     = rec.prev_xform;
                prim.world_bounds       = rec.world_bounds;
                prim.instance_id        = ent_id;
                prim.material_id        = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
                prim.shading_model_id   = rec.default_model_id;
                prim.material_params    = rec.default_params;
                prim.packed_params      = rec.default_packed_params;
                prim.custom_pipeline_id = rec.default_pipe;
                prim.cast_shadows       = rec.cast_shadows;
            } else {
                for (uint s_idx = 0; s_idx < new_count; ++s_idx) {
                    const auto& surf    = sel_lod.surfaces[s_idx];
                    auto&       prim    = scene.meshes[rec.mesh_first + s_idx];
                    prim                = MeshPrimitive{};
                    prim.geometry       = geom;
                    prim.submesh_index  = s_idx;
                    prim.first_index    = surf.slice.first_index;
                    prim.index_count    = surf.slice.index_count;
                    prim.material       = surf.material.valid() ? surf.material : rec.default_material;
                    prim.transform      = rec.world_xform;
                    prim.prev_transform = rec.prev_xform;
                    prim.world_bounds   = Bounds3D(surf.min_bounds, surf.max_bounds).transformed(rec.world_xform);
                    prim.instance_id    = ent_id;
                    prim.material_id    = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
                    prim.cast_shadows   = rec.cast_shadows;

                    if (surf.material.valid() && surf.material != rec.default_material) {
                        auto surf_res           = resolve_material(surf.material);
                        prim.shading_model_id   = surf_res.model_id;
                        prim.material_params    = surf_res.params;
                        prim.packed_params      = std::move(surf_res.packed_params);
                        prim.custom_pipeline_id = surf_res.pipe;
                        any_params_pending |= surf_res.params_pack_pending;
                    } else {
                        prim.shading_model_id   = rec.default_model_id;
                        prim.material_params    = rec.default_params;
                        prim.packed_params      = rec.default_packed_params;
                        prim.custom_pipeline_id = rec.default_pipe;
                    }
                }
            }
        } else {
            if (rec.mesh_count > 0) {
                needs_compaction = true;
            }
            rec.mesh_count = 0;
        }

        // 2. Meshlet cluster primitives (patch in-place if count unchanged)
        if (capabilities.supported_primitives.contains(PrimitiveSupport::MESHLET) && sel_lod.meshlet.has_value()) {
            if (rec.meshlet_count != 1u) {
                if (rec.meshlet_count > 0) {
                    needs_compaction = true;
                }
                rec.meshlet_first = static_cast<uint>(scene.meshlets.size());
                rec.meshlet_count = 1u;
                scene.meshlets.resize(rec.meshlet_first + 1u);
            }

            auto& prim              = scene.meshlets[rec.meshlet_first];
            prim                    = MeshletPrimitive{};
            prim.geometry           = *sel_lod.meshlet;
            prim.meshlet_offset     = 0;
            prim.meshlet_count      = sel_lod.meshlet->meshlet_count;
            prim.material           = rec.default_material;
            prim.transform          = rec.world_xform;
            prim.prev_transform     = rec.prev_xform;
            prim.world_bounds       = rec.world_bounds;
            prim.instance_id        = ent_id;
            prim.material_id        = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
            prim.shading_model_id   = rec.default_model_id;
            prim.material_params    = rec.default_params;
            prim.packed_params      = rec.default_packed_params;
            prim.custom_pipeline_id = rec.default_pipe;
            prim.cast_shadows       = rec.cast_shadows;
        } else {
            if (rec.meshlet_count > 0) {
                needs_compaction = true;
            }
            rec.meshlet_count = 0;
        }

        // 3. Ray tracing BVH instances (patch in-place if count unchanged)
        if (capabilities.supported_primitives.contains(PrimitiveSupport::BVH) && sel_lod.ray_tracing.has_value()) {
            if (rec.bvh_count != 1u) {
                if (rec.bvh_count > 0) {
                    needs_compaction = true;
                }
                rec.bvh_first = static_cast<uint>(scene.bvh_instances.size());
                rec.bvh_count = 1u;
                scene.bvh_instances.resize(rec.bvh_first + 1u);
            }

            auto&      prim            = scene.bvh_instances[rec.bvh_first];
            const uint triangle_offset = prim.instance_custom_index;
            prim                       = BVHPrimitive{};
            prim.blas                  = sel_lod.ray_tracing->blas.handle;
            // Set the triangle offset when packing the TLAS. An unchanged
            // instance retains its offset even on a previous-transform patch.
            prim.instance_custom_index = triangle_offset;
            prim.mask                  = 0xFF;
            prim.transform             = rec.world_xform;
            prim.world_bounds          = rec.world_bounds;
        } else {
            if (rec.bvh_count > 0) {
                needs_compaction = true;
            }
            rec.bvh_count = 0;
        }

        track_pending_pack(rec_idx, rec, any_params_pending);

        rec.dirty_assets    = false;
        rec.dirty_transform = false;
        rec.dirty_lod       = false;
        rec.dirty_material  = false;
        index_retained_mesh_deps(rec_idx);
    }

    // Re-queue entities whose async mesh loads are still pending so stationary entities
    // become visible as soon as the asset finishes loading.
    for (Entity entity : pending_mesh_entities) {
        dirty_asset_entities.insert(entity);
    }

    // 6. Compact retained records & scene slices only when entities were removed or changed submesh counts.
    if (needs_compaction) {
        rt_dirty = true;
        Vector<RetainedMeshRecord> new_records;
        Vector<MeshPrimitive>      new_meshes;
        Vector<MeshletPrimitive>   new_meshlets;
        Vector<BVHPrimitive>       new_bvhs;
        new_records.reserve(retained_meshes.size());
        new_meshes.reserve(scene.meshes.size());
        new_meshlets.reserve(scene.meshlets.size());
        new_bvhs.reserve(scene.bvh_instances.size());

        entity_to_retained_idx.clear();
        retained_skinned_indices.clear();
        retained_multi_lod_indices.clear();
        moved_last_frame_indices.clear();
        dirty_transform_indices.clear();
        dirty_lod_indices.clear();
        dirty_material_indices.clear();
        pending_params_pack_indices.clear();

        for (auto& rec : retained_meshes) {
            if (!rec.alive) {
                continue;
            }
            const uint new_idx                 = static_cast<uint>(new_records.size());
            entity_to_retained_idx[rec.entity] = new_idx;
            if (rec.is_skinned) {
                retained_skinned_indices.push_back(new_idx);
            }
            const bool is_multi_lod = rec.geometry_entry && rec.geometry_entry->lods.size() > 1;
            if (is_multi_lod) {
                retained_multi_lod_indices.push_back(new_idx);
            }
            if (rec.pending_params_pack) {
                pending_params_pack_indices.push_back(new_idx);
            }

            RetainedMeshRecord copy     = rec;
            copy.in_multi_lod_list      = is_multi_lod;
            copy.dirty_queued           = false;
            copy.dirty_transform_queued = false;
            copy.dirty_lod_queued       = false;
            copy.dirty_material_queued  = false;
            copy.mesh_first             = static_cast<uint>(new_meshes.size());
            for (uint s = 0; s < rec.mesh_count; ++s) {
                new_meshes.push_back(std::move(scene.meshes[rec.mesh_first + s]));
            }
            copy.meshlet_first = static_cast<uint>(new_meshlets.size());
            for (uint s = 0; s < rec.meshlet_count; ++s) {
                new_meshlets.push_back(std::move(scene.meshlets[rec.meshlet_first + s]));
            }
            copy.bvh_first = static_cast<uint>(new_bvhs.size());
            for (uint s = 0; s < rec.bvh_count; ++s) {
                new_bvhs.push_back(std::move(scene.bvh_instances[rec.bvh_first + s]));
            }
            new_records.push_back(std::move(copy));
        }

        retained_meshes     = std::move(new_records);
        scene.meshes        = std::move(new_meshes);
        scene.meshlets      = std::move(new_meshlets);
        scene.bvh_instances = std::move(new_bvhs);

        clear_mesh_dependency_indices();
        for (uint idx = 0; idx < static_cast<uint>(retained_meshes.size()); ++idx) {
            index_retained_mesh_deps(idx);
        }
    }

    // 7. Update skinning jobs & deformed geometry pointers only for retained skinned entities.
    HashSet<uint> active_skinned_entities;
    if (skinning_pass && skinning_pass->is_initialized()) {
        for (uint rec_idx : retained_skinned_indices) {
            const auto& rec = retained_meshes[rec_idx];
            if (!rec.alive || !rec.geometry_entry || rec.geometry_entry->lods.empty()) {
                continue;
            }
            auto skinned_comp = ecs_world.registry.try_get<SkinnedMesh>(rec.entity);
            if (!skinned_comp || skinned_comp->bone_matrices.empty()) {
                continue;
            }

            const auto& sel_lod = rec.geometry_entry->lods[rec.selected_lod];
            if (!sel_lod.indexed.has_value() || !sel_lod.indexed->stream_offsets.has_skinning()) {
                continue;
            }

            const uint entity_id  = static_cast<uint>(entt::to_integral(rec.entity));
            bool       needs_copy = false;
            auto       deformed   = skinning_pass->acquire_deformed_geometry(entity_id, *sel_lod.indexed, needs_copy);
            active_skinned_entities.insert(entity_id);

            SkinningJob job{};
            job.entity_id          = entity_id;
            job.source_geometry    = *sel_lod.indexed;
            job.deformed_geometry  = deformed;
            job.bone_matrices      = skinned_comp->bone_matrices;
            job.mode               = skinned_comp->mode;
            job.needs_static_copy  = needs_copy;
            job.tangent_components = 4;
            skinning_jobs.push_back(std::move(job));

            for (uint s = 0; s < rec.mesh_count; ++s) {
                scene.meshes[rec.mesh_first + s].geometry = deformed;
            }
            for (uint s = 0; s < rec.meshlet_count; ++s) {
                scene.meshlets[rec.meshlet_first + s].geometry.vertex_storage_slice = deformed.vertex_slice;
            }
        }
        skinning_pass->prune_unused(active_skinned_entities);
    }

    if (lod_reference_position.has_value()) {
        prev_lod_camera_pos = *lod_reference_position;
        has_prev_lod_camera = true;
    }
}

void RenderWorld::Impl::extract_sdfs(const World& ecs_world)
{
    auto sdf_view = ecs_world.registry.view<SDFVolume>();
    for (auto entity : sdf_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<SDFVolume>>(entity)) {
            continue;
        }
        auto& sdf_comp = sdf_view.get<SDFVolume>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        auto prim               = SDFPrimitive{};
        prim.shape_type         = sdf_comp.shape_type;
        prim.blend_op           = sdf_comp.blend_op;
        prim.parameters         = sdf_comp.parameters;
        prim.material           = sdf_comp.material;
        prim.transform          = world_xform;
        prim.world_bounds       = Bounds3D(Vector3(-sdf_comp.parameters.x), Vector3(sdf_comp.parameters.x)).transformed(world_xform);
        prim.instance_id        = static_cast<uint>(entt::to_integral(entity));
        prim.material_id        = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
        prim.shading_model_id   = 0;
        prim.custom_pipeline_id = CustomPipelineID::standard();
        prim.material_params    = MaterialParams{};

        if (sdf_comp.material.valid() && asset_server) {
            auto mat_pin = asset_server->get_asset(sdf_comp.material);
            if (!mat_pin) {
                (void)asset_server->load_asset<MaterialAsset>(sdf_comp.material.guid);
                mat_pin = asset_server->get_asset(sdf_comp.material);
            }
            if (const MaterialAsset* mat_ptr = mat_pin.get()) {
                if (mat_ptr->matshader.valid()) {
                    prim.shading_model_id = mat_ptr->matshader.guid;
                } else if (auto resolved = ShadingModelRegistry::resolve_id(mat_ptr->shader_id)) {
                    prim.shading_model_id = *resolved;
                }
                prim.material_params.base_color   = mat_ptr->base_color_factor;
                prim.material_params.roughness    = mat_ptr->roughness_factor;
                prim.material_params.metallic     = mat_ptr->metallic_factor;
                prim.material_params.alpha_cutoff = mat_ptr->alpha_cutoff;
            }
        }

        scene.sdfs.push_back(prim);
    }
}

void RenderWorld::Impl::release_ray_tracing_scene()
{
    if (persistent_tlas.valid() || rt_vertices.valid() || rt_indices.valid() || rt_materials.valid() || rt_lights.valid()) {
        RHI::get_current_device().wait();
        persistent_tlas.destroy();
        rt_vertices.destroy();
        rt_indices.destroy();
        rt_materials.destroy();
        rt_lights.destroy();
    }
    scene.scene_tlas              = {};
    scene.scene_vbuffer           = {};
    scene.scene_ibuffer           = {};
    scene.scene_materials         = {};
    scene.emissive_triangles      = {};
    scene.emissive_triangle_count = 0;
    rt_dirty                      = true;
}

void RenderWorld::Impl::build_acceleration_structures(const RendererCapabilities& capabilities)
{
    if (!capabilities.features.contains(RendererCapabilityFlag::HARDWARE_RAYTRACING) ||
        scene.bvh_instances.empty() || !RHI::api() || !RHI::get_current_device().features.acceleration_structure) {
        release_ray_tracing_scene();
        return;
    }
    if (!rt_dirty && scene.has_ray_tracing_scene()) return;
    release_ray_tracing_scene();

    Vector<GPUTlasInstance>  instances;
    Vector<PathTracerVertex> vertices;
    Vector<uint>             indices;
    Vector<MaterialParams>   materials;
    Vector<EmissiveTriangle> lights;
    for (const auto& rec : retained_meshes) {
        if (!rec.alive || !rec.mesh_count) continue;
        if (!rec.bvh_count || !rec.geometry_entry || rec.is_skinned) {
            spdlog::error("Ray tracing scene unavailable: mesh lacks a built static BLAS");
            return;
        }
        const auto& rt = *rec.geometry_entry->lods[rec.selected_lod].ray_tracing;
        if (!rt.is_built || !rt.blas.valid()) return;

        // A BLAS contains one indexed geometry. Encode its first global triangle
        // in the 24-bit instance ID, so local primitive IDs can address the
        // packed shading data without an extra descriptor in every query pass.
        if (indices.size() / 3 > 0xffffff) {
            spdlog::error("Ray tracing scene exceeds the 24-bit instance triangle offset");
            return;
        }
        auto& prim                 = scene.bvh_instances[rec.bvh_first];
        prim.instance_custom_index = static_cast<uint>(indices.size() / 3);
        GPUTlasInstance instance{};
        instance.custom_data = prim.instance_custom_index;
        instance.blas        = prim.blas;
        instance.mask        = static_cast<ubyte>(prim.mask);
        for (uint row = 0; row < 3; ++row) {
            for (uint col = 0; col < 4; ++col)
                instance.transform[row][col] = prim.transform[col][row];
        }
        instances.push_back(instance);

        const auto  normal_matrix = glm::transpose(glm::inverse(Matrix3x3(prim.transform)));
        const usize base          = indices.size();
        indices.resize(base + rt.indices.size(), UINT32_MAX);
        // A shared vertex may have different materials on adjacent surfaces.
        // Preserve BLAS triangle order even when surfaces are listed out of order.
        for (uint s = 0; s < rec.mesh_count; ++s) {
            const auto& mesh = scene.meshes[rec.mesh_first + s];
            const usize end  = usize(mesh.first_index) + mesh.index_count;
            if (end > rt.indices.size() || mesh.first_index % 3 || mesh.index_count % 3) return;
            const uint material = static_cast<uint>(materials.size());
            materials.push_back(mesh.material_params);
            const Vector3 emission(mesh.material_params.emissive);
            for (usize i = mesh.first_index; i < end; i += 3) {
                Vector3 p[3];
                for (uint j = 0; j < 3; ++j) {
                    p[j] = Vector3(prim.transform * Vector4(rt.positions[rt.indices[i + j]], 1.0f));
                }
                const auto    cross  = glm::cross(p[1] - p[0], p[2] - p[0]);
                const float   length = glm::length(cross);
                const Vector3 face   = length > 0 ? cross / length : Vector3(0, 1, 0);
                if (length > 0 && glm::any(glm::greaterThan(emission, Vector3(0)))) {
                    lights.push_back({p[0], p[1], p[2], face, emission, length * 0.5f});
                }
                for (uint j = 0; j < 3; ++j) {
                    const uint    v       = rt.indices[i + j];
                    const Vector3 n       = rt.normals.empty() ? face : normal_matrix * rt.normals[v];
                    indices[base + i + j] = static_cast<uint>(vertices.size());
                    vertices.emplace_back(p[j], glm::length2(n) > 0 ? glm::normalize(n) : face, Vector3(1), emission, material);
                }
            }
        }
    }
    if (instances.size() != scene.bvh_instances.size() || vertices.empty() ||
        std::find(indices.begin(), indices.end(), UINT32_MAX) != indices.end()) {
        spdlog::error("Ray tracing scene unavailable: incomplete triangle or instance mapping");
        return;
    }

    auto&      device      = RHI::get_current_device();
    const uint light_count = static_cast<uint>(lights.size());
    if (lights.empty()) lights.emplace_back(); // non-null binding with a zero logical count
    rt_vertices  = device.create_mapped_buffer("rt_vertices", GPUBufferUsage::STORAGE, vertices.data(), vertices.size());
    rt_indices   = device.create_mapped_buffer("rt_indices", GPUBufferUsage::STORAGE, indices.data(), indices.size());
    rt_materials = device.create_mapped_buffer("rt_materials", GPUBufferUsage::STORAGE, materials.data(), materials.size());
    rt_lights    = device.create_mapped_buffer("rt_lights", GPUBufferUsage::STORAGE, lights.data(), lights.size());
    if (!rt_vertices.valid() || !rt_indices.valid() || !rt_materials.valid() || !rt_lights.valid()) return;

    GPUTlasDescriptor desc{};
    desc.label         = "render_world_scene_tlas";
    desc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
    desc.max_instances = static_cast<uint>(instances.size());
    persistent_tlas    = device.create_tlas(desc);
    if (!persistent_tlas.valid()) return;
    GPUBufferDescriptor scratch_desc{};
    scratch_desc.label           = "tlas_scratch";
    scratch_desc.size            = std::max<GPUSize64>(device.get_tlas_sizes(persistent_tlas).build_size, 256);
    scratch_desc.usage           = GPUBufferUsage::STORAGE;
    scratch_desc.virtual_address = true;
    auto scratch                 = device.create_buffer(scratch_desc);
    if (!scratch.valid()) return;
    auto cmd = device.create_command_buffer({});
    if (!cmd.valid()) {
        scratch.destroy();
        return;
    }
    GPUTlasBuildEntry build{};
    build.tlas      = persistent_tlas;
    build.instances = instances;
    cmd.build_tlases(scratch, build);
    cmd.submit();
    // As with the geometry cache upload, finish before publishing to any
    // frame graph, including consumers on another queue.
    device.wait();
    scratch.destroy();

    scene.scene_vbuffer           = {rt_vertices, 0, rt_vertices.size};
    scene.scene_ibuffer           = {rt_indices, 0, rt_indices.size};
    scene.scene_materials         = {rt_materials, 0, rt_materials.size};
    scene.emissive_triangles      = {rt_lights, 0, rt_lights.size};
    scene.emissive_triangle_count = light_count;
    scene.scene_tlas              = persistent_tlas;
    ++scene.ray_tracing_revision;
    rt_dirty = false;
}

void RenderWorld::Impl::extract_volumes(const World& ecs_world)
{
    auto vol_view = ecs_world.registry.view<VolumeMedium>();
    for (auto entity : vol_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<VolumeMedium>>(entity)) {
            continue;
        }
        const auto& vol_comp = vol_view.get<VolumeMedium>(entity);
        if (vol_comp.density <= 0.0f && vol_comp.emission == Vector3(0.0f)) {
            continue;
        }

        const Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        VolumePrimitive prim{};
        prim.shape          = vol_comp.shape;
        prim.local_to_world = world_xform;
        prim.world_to_local = glm::inverse(world_xform);
        prim.extents        = vol_comp.extents;
        prim.albedo         = vol_comp.albedo;
        prim.density        = vol_comp.density;
        prim.anisotropy     = vol_comp.anisotropy;
        prim.emission       = vol_comp.emission;
        prim.height_falloff = vol_comp.height_falloff;
        prim.base_height    = vol_comp.base_height;
        prim.edge_falloff   = vol_comp.edge_falloff;
        prim.instance_id    = static_cast<uint>(entt::to_integral(entity));

        if (vol_comp.shape == VolumeShape::SPHERE) {
            const float r     = std::max(0.001f, vol_comp.extents.x);
            prim.world_bounds = Bounds3D(Vector3(-r), Vector3(r)).transformed(world_xform);
        } else if (vol_comp.shape == VolumeShape::BOX) {
            const Vector3 ext = glm::max(vol_comp.extents, Vector3(0.001f));
            prim.world_bounds = Bounds3D(-ext, ext).transformed(world_xform);
        } else {
            prim.world_bounds = Bounds3D(Vector3(-1e6f), Vector3(1e6f));
        }

        scene.volumes.push_back(prim);
    }
}

void RenderWorld::Impl::extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities)
{
    if (!capabilities.supported_primitives.contains(PrimitiveSupport::GAUSSIAN_SPLAT) || !asset_server) {
        return;
    }

    auto gsplat_view = ecs_world.registry.view<GaussianSplatComponent>();
    for (auto entity : gsplat_view) {
        if (is_entity_editor_hidden(entity) || ecs_world.registry.any_of<Disabled<GaussianSplatComponent>>(entity)) {
            continue;
        }
        const auto& comp = gsplat_view.get<GaussianSplatComponent>(entity);
        if (!comp.visible || !comp.asset.valid()) {
            continue;
        }

        const GaussianSplatEntry* entry = geometry_cache.get_gaussian_splat(comp.asset);
        if (!entry) {
            auto asset_opt = asset_server->get_asset<GaussianSplatAsset>(comp.asset);
            if (!asset_opt) {
                (void)asset_server->load_asset<GaussianSplatAsset>(comp.asset.guid);
                asset_opt = asset_server->get_asset<GaussianSplatAsset>(comp.asset);
            }
            if (!asset_opt) {
                continue;
            }
            entry = geometry_cache.acquire_gaussian_splat(comp.asset, *asset_opt);
        }

        if (!entry || !entry->geometry.valid()) {
            continue;
        }

        const Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

        GaussianSplatPrimitive prim{};
        prim.geometry           = entry->geometry;
        prim.geometry.sh_degree = std::min(entry->geometry.sh_degree, comp.max_sh_degree);
        prim.transform          = world_xform;
        prim.prev_transform     = world_xform;
        prim.world_bounds       = entry->bounds.transformed(world_xform);
        prim.instance_id        = static_cast<uint>(entt::to_integral(entity));
        prim.opacity_scale      = std::clamp(comp.opacity_scale, 0.0f, 2.0f);

        scene.gaussian_splats.push_back(prim);
    }
}

template <typename T, typename ShadowPred>
static View<uint> cull_collection(
    const Vector<T>&     items,
    View<uint>           source_indices,
    bool                 has_source,
    const CullQueryDesc& desc,
    MemoryArena*         arena,
    ShadowPred&&         passes_shadow)
{
    const usize max_count = has_source ? source_indices.size() : items.size();
    if (max_count == 0 || items.empty() || !arena) {
        return {};
    }

    uint* out_buf = static_cast<uint*>(arena->allocate(sizeof(uint) * max_count, alignof(uint)));
    if (!out_buf) {
        return {};
    }

    usize out_count = 0;
    auto  test_item = [&](uint idx) {
        if (idx >= static_cast<uint>(items.size())) {
            return;
        }
        const auto& item = items[idx];
        if (desc.filter.cast_shadows_only && !passes_shadow(item)) {
            return;
        }
        if (desc.test_bounds(item.world_bounds)) {
            out_buf[out_count++] = idx;
        }
    };

    if (has_source) {
        for (uint idx : source_indices) {
            test_item(idx);
        }
    } else {
        for (uint idx = 0; idx < static_cast<uint>(items.size()); ++idx) {
            test_item(idx);
        }
    }

    return View<uint>(out_buf, out_count);
}

CullResult RenderWorld::Impl::execute_cull_query(const CullQueryDesc& desc, MemoryArena* arena) const
{
    CullResult result{};
    if (!arena) {
        return result;
    }

    const auto& types         = desc.filter.primitive_types;
    const bool  want_meshes   = types.contains(CullPrimitiveType::MESH);
    const bool  want_meshlets = types.contains(CullPrimitiveType::MESHLET);

    // Use SceneOctTree acceleration when querying retained mesh/meshlet entities without a .from() source.
    if (!desc.source.has_value() && !retained_meshes.empty() && (want_meshes || want_meshlets)) {
        uint* mesh_buf      = (want_meshes && !scene.meshes.empty())
                                  ? static_cast<uint*>(arena->allocate(sizeof(uint) * scene.meshes.size(), alignof(uint)))
                                  : nullptr;
        uint* meshlet_buf   = (want_meshlets && !scene.meshlets.empty())
                                  ? static_cast<uint*>(arena->allocate(sizeof(uint) * scene.meshlets.size(), alignof(uint)))
                                  : nullptr;
        usize mesh_count    = 0;
        usize meshlet_count = 0;

        auto emit_entity = [&](Entity entity, const Bounds3D& elem_bounds) {
            if (!desc.test_bounds(elem_bounds)) {
                return;
            }
            auto it = entity_to_retained_idx.find(entity);
            if (it == entity_to_retained_idx.end()) {
                return;
            }
            const auto& rec = retained_meshes[it->second];
            if (!rec.alive) {
                return;
            }
            if (desc.filter.cast_shadows_only && !rec.cast_shadows) {
                return;
            }

            if (mesh_buf && rec.mesh_count > 0) {
                if (rec.mesh_count == 1) {
                    mesh_buf[mesh_count++] = rec.mesh_first;
                } else {
                    for (uint s = 0; s < rec.mesh_count; ++s) {
                        const uint idx = rec.mesh_first + s;
                        if (desc.test_bounds(scene.meshes[idx].world_bounds)) {
                            mesh_buf[mesh_count++] = idx;
                        }
                    }
                }
            }
            if (meshlet_buf && rec.meshlet_count > 0) {
                for (uint s = 0; s < rec.meshlet_count; ++s) {
                    meshlet_buf[meshlet_count++] = rec.meshlet_first + s;
                }
            }
        };

        mesh_octree.traverse(
            [&](const Bounds3D& node_bounds) {
                return desc.test_bounds(node_bounds);
            },
            [&](Entity entity, const Bounds3D& elem_bounds) {
                emit_entity(entity, elem_bounds);
                return true;
            });

        for (Entity entity : out_of_bounds_mesh_entities) {
            if (auto it = entity_to_retained_idx.find(entity); it != entity_to_retained_idx.end()) {
                emit_entity(entity, retained_meshes[it->second].world_bounds);
            }
        }

        if (mesh_buf) {
            result.mesh_indices = View<uint>(mesh_buf, mesh_count);
        }
        if (meshlet_buf) {
            result.meshlet_indices = View<uint>(meshlet_buf, meshlet_count);
        }
    } else {
        const CullResult empty_source{};
        const auto&      src = desc.source ? *desc.source : empty_source;
        if (want_meshes) {
            result.mesh_indices = cull_collection(
                scene.meshes, src.mesh_indices, desc.source.has_value(), desc, arena,
                [](const MeshPrimitive& p) {
                    return p.cast_shadows;
                });
        }
        if (want_meshlets) {
            result.meshlet_indices = cull_collection(
                scene.meshlets, src.meshlet_indices, desc.source.has_value(), desc, arena,
                [](const MeshletPrimitive& p) {
                    return p.cast_shadows;
                });
        }
    }
    const CullResult empty_source{};
    const auto&      src = desc.source ? *desc.source : empty_source;
    if (types.contains(CullPrimitiveType::SDF)) {
        result.sdf_indices = cull_collection(
            scene.sdfs, src.sdf_indices, desc.source.has_value(), desc, arena,
            [](const SDFPrimitive& p) {
                return p.cast_shadows;
            });
    }
    if (types.contains(CullPrimitiveType::VOLUME)) {
        result.volume_indices = cull_collection(
            scene.volumes, src.volume_indices, desc.source.has_value(), desc, arena,
            [](const VolumePrimitive&) {
                return false;
            });
    }
    if (types.contains(CullPrimitiveType::GAUSSIAN_SPLAT)) {
        result.gaussian_splat_indices = cull_collection(
            scene.gaussian_splats, src.gaussian_splat_indices, desc.source.has_value(), desc, arena,
            [](const GaussianSplatPrimitive&) {
                return false;
            });
    }

    return result;
}

CullResult CullQuery::execute(MemoryArena* arena) const
{
    if (!world || !arena) {
        return {};
    }
    return world->execute_cull_query(desc, arena);
}
