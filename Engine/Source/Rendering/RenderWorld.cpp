#include <Lyra/Components/Sun.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Rendering/MeshLOD.h>
#include <Lyra/Components/SDFVolume.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Components/VolumeMedium.h>
#include <Lyra/Components/GaussianSplat.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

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

RenderWorld::RenderWorld(GeometryCache& geometry_cache, AssetServer* ams)
    : geometry_cache(geometry_cache), asset_server(ams)
{
    // do nothing
}

void RenderWorld::reset_temporal_history()
{
    has_prev_view                   = false;
    frame_index                     = 0;
    prev_unjittered_view_projection = Matrix4x4(1.0f);
    prev_entity_transforms.clear();
}

// todo: evolve full per-frame extraction to retained gpu scene:
//   1. spatial acceleration (octree/bvh) for camera frustum extraction
//   2. dirty transform tracking to avoid full re-extraction of static geometry
//   3. persistent gpu instance buffers with compute culling
void RenderWorld::extract(const World& ecs_world, const RendererCapabilities& capabilities, float /*delta_time*/)
{
    scene.clear();
    skinning_jobs.clear();

    extract_view(ecs_world);
    extract_lights(ecs_world);
    extract_meshes(ecs_world, capabilities);
    extract_sdfs(ecs_world);
    extract_volumes(ecs_world);
    extract_gaussian_splats(ecs_world, capabilities);
    build_acceleration_structures(capabilities);
}

void RenderWorld::extract_view(const World& ecs_world)
{
    auto cam_view = ecs_world.registry.view<Camera>();
    for (auto entity : cam_view) {
        auto& cam = cam_view.get<Camera>(entity);

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);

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

        view.unjittered_view_projection = unjittered_vp;
        view.prev_view_projection       = has_prev_view ? prev_unjittered_view_projection : unjittered_vp;
        prev_unjittered_view_projection = unjittered_vp;
        has_prev_view                   = true;

        Matrix4x4 jittered_proj = proj;
        if (taa_jitter_enabled && view.render_extent.width > 0 && view.render_extent.height > 0) {
            const Vector2 jitter_px  = compute_taa_jitter_pixels(frame_index);
            const Vector2 jitter_ndc = Vector2(
                jitter_px.x * 2.0f / static_cast<float>(view.render_extent.width),
                jitter_px.y * 2.0f / static_cast<float>(view.render_extent.height));
            jittered_proj[2][0] += jitter_ndc.x;
            jittered_proj[2][1] += jitter_ndc.y;
            view.jitter_offset = jitter_px;
        } else {
            view.jitter_offset = Vector2(0.0f);
        }

        view.projection          = jittered_proj;
        view.view                = inv_world_xform;
        view.view_projection     = view.projection * view.view;
        view.inv_view            = world_xform;
        view.inv_projection      = glm::inverse(jittered_proj);
        view.inv_view_projection = glm::inverse(view.view_projection);
        view.camera_position     = Vector3(world_xform[3]);
        view.near_plane          = cam.near_plane;
        view.far_plane           = cam.far_plane;
        view.fov                 = cam.fov;
        view.frame_index         = frame_index++;

        if (auto exp = ecs_world.registry.try_get<CameraExposure>(entity)) {
            view.exposure_scale = get_camera_exposure_scale(*exp);
            view.ev100          = get_camera_ev100(*exp);
        } else {
            view.exposure_scale = 1.0f / (1.2f * std::pow(2.0f, 13.0f));
            view.ev100          = 13.0f;
        }

        break; // primary camera
    }
}

void RenderWorld::extract_lights(const World& ecs_world)
{
    // directional lights
    auto dir_view = ecs_world.registry.view<DirectionalLight>();
    for (auto entity : dir_view) {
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

        if (auto sun = ecs_world.registry.try_get<Sun>(entity)) {
            l.angular_radius = sun->angular_radius;
            l.halo_size      = sun->halo_size;
            l.halo_falloff   = sun->halo_falloff;
            l.limb_darkening = sun->limb_darkening;
        }

        scene.directional_lights.push_back(l);
    }

    auto sun_view = ecs_world.registry.view<Sun>(entt::exclude<DirectionalLight>);
    for (auto entity : sun_view) {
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
        auto& sky               = sky_view.get<SkyLight>(entity);
        scene.ambient_intensity = sky.intensity;
        scene.ambient_color     = sky.color;
        scene.env_sh            = sky.sh9;
    }
}

void RenderWorld::extract_meshes(const World& ecs_world, const RendererCapabilities& capabilities)
{
    // determine geometry forms required by the active renderer
    GeometryForms requested = GeometryForm::INDEXED;
    if (capabilities.supported_primitives.contains(PrimitiveSupport::MESHLET)) {
        requested |= GeometryForm::MESHLET;
    }
    if (capabilities.supported_primitives.contains(PrimitiveSupport::BVH) &&
        RHI::get_current_device().features.acceleration_structure) {
        requested |= GeometryForm::RAY_TRACING;
    }

    HashMap<Entity, Matrix4x4> next_prev_transforms;
    HashSet<uint>              active_skinned_entities;

    auto extract_entity = [&](
                              Entity              entity,
                              MeshAssetHandle     mesh_handle,
                              MaterialAssetHandle mat_handle,
                              GeometryForms       preferred_forms,
                              const SkinnedMesh*  skinned_comp) {
        if (!mesh_handle.valid()) {
            return;
        }

        Matrix4x4 world_xform = get_entity_world_transform(ecs_world, entity);
        Matrix4x4 prev_xform  = world_xform;
        if (auto prev_it = prev_entity_transforms.find(entity); prev_it != prev_entity_transforms.end()) {
            prev_xform = prev_it->second;
        }
        next_prev_transforms[entity] = world_xform;

        // resolve or acquire gpu geometry
        const MeshGeometryEntry* entry = geometry_cache.get(mesh_handle);
        if (!entry) {
            if (const auto proc = find_procedural_mesh(mesh_handle.guid)) {
                entry = geometry_cache.acquire(mesh_handle, *proc, requested | preferred_forms);
            } else if (asset_server) {
                auto mesh_asset = asset_server->get_asset(mesh_handle);
                if (!mesh_asset) {
                    (void)asset_server->load_asset<MeshAsset>(mesh_handle.guid);
                    mesh_asset = asset_server->get_asset(mesh_handle);
                }
                if (mesh_asset) {
                    entry = geometry_cache.acquire(mesh_handle, *mesh_asset, requested | preferred_forms);
                }
            }
        } else {
            auto needed = (requested | preferred_forms);
            if ((entry->loaded_forms & needed) != needed) {
                if (const auto proc = find_procedural_mesh(mesh_handle.guid)) {
                    entry = geometry_cache.acquire(mesh_handle, *proc, needed);
                } else if (asset_server) {
                    if (auto mesh_asset = asset_server->get_asset(mesh_handle)) {
                        entry = geometry_cache.acquire(mesh_handle, *mesh_asset, needed);
                    }
                }
            }
        }

        if (!entry || entry->lods.empty()) {
            return;
        }

        const Bounds3D world_bounds = entry->local_bounds.transformed(world_xform);
        const uint     lod_index    = MeshLODSelector::select(*entry, world_bounds, view);
        const auto&    selected_lod = entry->lods[lod_index];

        auto resolve_material = [&](MaterialAssetHandle handle) -> std::tuple<ShadingModel, ShadingModelID, MaterialParams, CustomPipelineID> {
            ShadingModel     model    = ShadingModel::STANDARD;
            ShadingModelID   model_id = BuiltinShadingModels::STANDARD;
            MaterialParams   params   = {};
            CustomPipelineID pipe     = CustomPipelineID::standard();

            if (handle.valid()) {
                const MaterialAsset* mat_ptr = nullptr;

                auto it = registered_materials.find(handle.guid);
                if (it != registered_materials.end()) {
                    mat_ptr = &it->second;
                } else if (auto proc_mat = find_procedural_material(handle.guid)) {
                    mat_ptr = proc_mat;
                } else if (asset_server) {
                    mat_ptr = asset_server->get_asset(handle);
                    if (!mat_ptr) {
                        (void)asset_server->load_asset<MaterialAsset>(handle.guid);
                        mat_ptr = asset_server->get_asset(handle);
                    }
                }

                if (mat_ptr) {
                    model                       = mat_ptr->shading_model;
                    model_id                    = mat_ptr->shading_model_id != 0 ? mat_ptr->shading_model_id : BuiltinShadingModels::from_enum(mat_ptr->shading_model);
                    params.base_color           = mat_ptr->base_color_factor;
                    params.roughness            = mat_ptr->roughness_factor;
                    params.metallic             = mat_ptr->metallic_factor;
                    params.clear_coat           = mat_ptr->clear_coat_factor;
                    params.clear_coat_roughness = mat_ptr->clear_coat_roughness;
                    params.emissive             = Vector4(mat_ptr->emissive_factor, 1.0f);
                    params.custom_data          = mat_ptr->custom_data;
                    params.alpha_cutoff         = mat_ptr->alpha_cutoff;
                }
            }
            return {model, model_id, params, pipe};
        };

        auto [default_model, default_model_id, default_params, default_pipe] = resolve_material(mat_handle);

        // prepare deformed geometry if this is a skinned mesh with valid skinning attributes & bones
        Optional<IndexedGeometry> deformed_indexed;

        const uint entity_id = static_cast<uint>(entt::to_integral(entity));
        if (skinned_comp && skinning_pass && skinning_pass->is_initialized() &&
            selected_lod.indexed.has_value() && selected_lod.indexed->stream_offsets.has_skinning() &&
            !skinned_comp->bone_matrices.empty()) {
            bool needs_copy  = false;
            deformed_indexed = skinning_pass->acquire_deformed_geometry(entity_id, *selected_lod.indexed, needs_copy);
            active_skinned_entities.insert(entity_id);

            SkinningJob job{};
            job.entity_id          = entity_id;
            job.source_geometry    = *selected_lod.indexed;
            job.deformed_geometry  = *deformed_indexed;
            job.bone_matrices      = skinned_comp->bone_matrices;
            job.mode               = skinned_comp->mode;
            job.needs_static_copy  = needs_copy;
            job.tangent_components = 4;
            skinning_jobs.push_back(std::move(job));
        }

        // 1. indexed trimesh extraction
        if (capabilities.supported_primitives.contains(PrimitiveSupport::MESH) && selected_lod.indexed.has_value()) {
            const auto& geom = deformed_indexed.has_value() ? *deformed_indexed : *selected_lod.indexed;
            if (selected_lod.surfaces.empty()) {
                auto prim               = MeshPrimitive{};
                prim.geometry           = geom;
                prim.first_index        = 0;
                prim.index_count        = geom.index_count;
                prim.material           = mat_handle;
                prim.transform          = world_xform;
                prim.prev_transform     = prev_xform;
                prim.world_bounds       = entry->local_bounds.transformed(world_xform);
                prim.instance_id        = entity_id;
                prim.material_id        = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
                prim.shading_model      = default_model;
                prim.shading_model_id   = default_model_id;
                prim.material_params    = default_params;
                prim.custom_pipeline_id = default_pipe;
                scene.meshes.push_back(prim);
            } else {
                for (uint s_idx = 0; s_idx < selected_lod.surfaces.size(); ++s_idx) {
                    const auto& surf    = selected_lod.surfaces[s_idx];
                    auto        prim    = MeshPrimitive{};
                    prim.geometry       = geom;
                    prim.submesh_index  = s_idx;
                    prim.first_index    = surf.slice.first_index;
                    prim.index_count    = surf.slice.index_count;
                    prim.material       = surf.material.valid() ? surf.material : mat_handle;
                    prim.transform      = world_xform;
                    prim.prev_transform = prev_xform;
                    prim.world_bounds   = Bounds3D(surf.min_bounds, surf.max_bounds).transformed(world_xform);
                    prim.instance_id    = entity_id;
                    prim.material_id    = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);

                    if (surf.material.valid() && surf.material != mat_handle) {
                        auto [surf_model, surf_model_id, surf_params, surf_pipe] = resolve_material(surf.material);
                        prim.shading_model                                       = surf_model;
                        prim.shading_model_id                                    = surf_model_id;
                        prim.material_params                                     = surf_params;
                        prim.custom_pipeline_id                                  = surf_pipe;
                    } else {
                        prim.shading_model      = default_model;
                        prim.shading_model_id   = default_model_id;
                        prim.material_params    = default_params;
                        prim.custom_pipeline_id = default_pipe;
                    }

                    scene.meshes.push_back(prim);
                }
            }
        }

        // 2. meshlet cluster presentation extraction
        if (capabilities.supported_primitives.contains(PrimitiveSupport::MESHLET) && selected_lod.meshlet.has_value()) {
            auto prim     = MeshletPrimitive{};
            prim.geometry = *selected_lod.meshlet;
            if (deformed_indexed.has_value()) {
                prim.geometry.vertex_storage_slice = deformed_indexed->vertex_slice;
            }
            prim.meshlet_offset     = 0;
            prim.meshlet_count      = selected_lod.meshlet->meshlet_count;
            prim.material           = mat_handle;
            prim.transform          = world_xform;
            prim.world_bounds       = entry->local_bounds.transformed(world_xform);
            prim.instance_id        = entity_id;
            prim.material_id        = static_cast<uint>(prim.material.guid & 0xFFFFFFFF);
            prim.shading_model      = default_model;
            prim.shading_model_id   = default_model_id;
            prim.material_params    = default_params;
            prim.custom_pipeline_id = default_pipe;
            scene.meshlets.push_back(prim);
        }

        // 3. ray tracing bvh instance extraction
        if (capabilities.supported_primitives.contains(PrimitiveSupport::BVH) && selected_lod.ray_tracing.has_value()) {
            auto prim                  = BVHPrimitive{};
            prim.blas                  = selected_lod.ray_tracing->blas.handle;
            prim.instance_custom_index = entity_id;
            prim.mask                  = 0xFF;
            prim.transform             = world_xform;
            prim.world_bounds          = entry->local_bounds.transformed(world_xform);
            scene.bvh_instances.push_back(prim);
        }
    };

    auto mesh_view = ecs_world.registry.view<Mesh>();
    for (auto entity : mesh_view) {
        auto& mesh_comp = mesh_view.get<Mesh>(entity);
        extract_entity(entity, mesh_comp.mesh, mesh_comp.material, mesh_comp.preferred_forms, nullptr);
    }

    auto skinned_view = ecs_world.registry.view<SkinnedMesh>();
    for (auto entity : skinned_view) {
        auto& skinned_comp = skinned_view.get<SkinnedMesh>(entity);
        extract_entity(entity, skinned_comp.mesh, skinned_comp.material, skinned_comp.preferred_forms, &skinned_comp);
    }

    if (skinning_pass && skinning_pass->is_initialized()) {
        skinning_pass->prune_unused(active_skinned_entities);
    }

    prev_entity_transforms = std::move(next_prev_transforms);
}

void RenderWorld::extract_sdfs(const World& ecs_world)
{
    auto sdf_view = ecs_world.registry.view<SDFVolume>();
    for (auto entity : sdf_view) {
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
        prim.shading_model      = ShadingModel::STANDARD;
        prim.shading_model_id   = BuiltinShadingModels::STANDARD;
        prim.custom_pipeline_id = CustomPipelineID::standard();
        prim.material_params    = MaterialParams{};

        if (sdf_comp.material.valid() && asset_server) {
            auto mat_ptr = asset_server->get_asset(sdf_comp.material);
            if (!mat_ptr) {
                (void)asset_server->load_asset<MaterialAsset>(sdf_comp.material.guid);
                mat_ptr = asset_server->get_asset(sdf_comp.material);
            }
            if (mat_ptr) {
                prim.shading_model                = mat_ptr->shading_model;
                prim.shading_model_id             = mat_ptr->shading_model_id != 0 ? mat_ptr->shading_model_id : BuiltinShadingModels::from_enum(mat_ptr->shading_model);
                prim.material_params.base_color   = mat_ptr->base_color_factor;
                prim.material_params.roughness    = mat_ptr->roughness_factor;
                prim.material_params.metallic     = mat_ptr->metallic_factor;
                prim.material_params.alpha_cutoff = mat_ptr->alpha_cutoff;
            }
        }

        scene.sdfs.push_back(prim);
    }
}

void RenderWorld::build_acceleration_structures(const RendererCapabilities& capabilities)
{
    if (!capabilities.features.contains(RendererFeature::HARDWARE_RAYTRACING) || scene.bvh_instances.empty()) {
        return;
    }

    if (!RHI::api()) {
        return;
    }

    auto& device = RHI::get_current_device();
    if (!device.features.acceleration_structure) {
        return;
    }

    // allocate / resize TLAS if needed
    if (!scene.scene_tlas.valid()) {
        auto tlas_desc          = GPUTlasDescriptor{};
        tlas_desc.label         = "render_world_scene_tlas";
        tlas_desc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
        tlas_desc.max_instances = static_cast<uint>(std::max<usize>(scene.bvh_instances.size(), 64));
        auto tlas               = device.create_tlas(tlas_desc);
        scene.scene_tlas        = tlas.handle;
    }
}

void RenderWorld::extract_volumes(const World& ecs_world)
{
    auto vol_view = ecs_world.registry.view<VolumeMedium>();
    for (auto entity : vol_view) {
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

void RenderWorld::extract_gaussian_splats(const World& ecs_world, const RendererCapabilities& capabilities)
{
    if (!capabilities.supported_primitives.contains(PrimitiveSupport::GAUSSIAN_SPLAT) || !asset_server) {
        return;
    }

    auto gsplat_view = ecs_world.registry.view<GaussianSplatComponent>();
    for (auto entity : gsplat_view) {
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
