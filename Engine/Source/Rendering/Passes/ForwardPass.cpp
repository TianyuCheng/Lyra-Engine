#include <Lyra/Graphics/RHIAPI.h>

#include <Lyra/Rendering/FrameUniforms.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

static void retire_pipeline_bundle(RenderPipelineBundle& bundle, ResourceRetire* retire)
{
    if (!retire) {
        bundle.destroy();
        return;
    }

    if (bundle.pipeline.valid()) {
        retire->retire(bundle.pipeline);
        bundle.pipeline = {};
    }
    for (auto& sm : bundle.shaders) {
        if (sm.valid()) {
            retire->retire(sm);
        }
    }
    bundle.shaders.clear();
    if (bundle.layout.layout.valid()) {
        retire->retire(bundle.layout.layout);
        bundle.layout.layout = {};
    }
    for (auto& bgl : bundle.layout.bind_group_layouts) {
        if (bgl.valid()) {
            retire->retire(bgl);
        }
    }
    bundle.layout.bind_group_layouts.clear();
    bundle.layout.bind_group_descriptors.clear();
    bundle.layout.bind_group_locations.clear();
    bundle.layout.immediate_size = 0;
}

bool ForwardPass::init(const RenderInitContext& ctx, const ForwardPassDesc& desc)
{
    if (valid()) {
        if (cached_color_format == desc.color_format && cached_depth_format == desc.depth_format) {
            return true;
        }
        destroy();
    }

    device              = ctx.device;
    compiler            = ctx.compiler;
    cached_color_format = desc.color_format;
    cached_depth_format = desc.depth_format;

    if (!ctx.system_resources || !ctx.system_resources->valid()) {
        return false;
    }

    // Prefer the default material over an arbitrary registry iteration order.
    auto model = ShadingModelRegistry::get_model(ShadingModelRegistry::id_from_shader_id("lyra:Standard"));
    if (!model) {
        auto models = ShadingModelRegistry::all_models();
        if (models.empty()) return false;
        model = std::move(models.front());
    }
    shader_cache = ctx.shader_cache;
    file_loader  = ctx.file_loader;
    auto shader  = MaterialShaderCompiler::specialize_asset(
        compiler, shader_cache, file_loader, resolve_compile_target(CompileTarget::AUTO, device.backend()),
        MaterialPassKind::FORWARD, *model);
    if (!shader) return false;
    canonical_model  = model->id;
    canonical_shader = std::move(*shader);

    material_textures = ctx.system_resources->material_textures;
    if (!material_textures || !material_textures->valid()) {
        if (!fallback_material_textures.init(device, *ctx.system_resources, MaterialTextureTable::FIRST_USER_SLOT + 1u)) {
            return false;
        }
        material_textures = &fallback_material_textures;
    }
    auto mat_tex_bgl = material_textures->get_layout();

    ReflectedPipelineLayout layout{};
    for (usize i = 0; i < canonical_shader.bind_group_layouts.size(); ++i) {
        if (i == 2) continue;
        auto& info = canonical_shader.bind_group_layouts[i];

        GPUBindGroupLayoutDescriptor bg{};
        bg.label   = info.label.empty() ? nullptr : info.label.c_str();
        bg.entries = info.entries;
        layout.bind_group_layouts.push_back(device.create_bind_group_layout(bg));
    }
    layout.immediate_size = canonical_shader.immediate_size;
    {
        Vector<GPUBindGroupLayoutHandle> bgl_handles;
        bgl_handles.reserve(layout.bind_group_layouts.size() + 1);
        for (const auto& bgl : layout.bind_group_layouts) {
            bgl_handles.push_back(bgl.handle);
        }
        bgl_handles.push_back(mat_tex_bgl);
        auto pdesc               = GPUPipelineLayoutDescriptor{};
        pdesc.bind_group_layouts = bgl_handles;
        pdesc.immediate_size     = layout.immediate_size;
        layout.layout            = device.create_pipeline_layout(pdesc);
    }
    if (!layout.layout.valid()) {
        return false;
    }
    pipeline_layout = std::move(layout);

    // initialize MeshPass with vertex bind group layout (Bind Group 1)
    if (pipeline_layout.bind_group_layouts.size() > 1) {
        mesh_pass.init(device, pipeline_layout.bind_group_layouts[1], desc.cache);
    }

    shadow_sampler = ctx.system_resources->samplers->get_nearest_clamp();

    default_shadow_map  = execute([&]() {
        auto desc   = GPUTextureDescriptor{};
        desc.label  = "forward_default_shadow_map";
        desc.size   = {1, 1, 1};
        desc.format = GPUTextureFormat::DEPTH32FLOAT;
        desc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
        return device.create_texture(desc);
    });
    default_shadow_view = default_shadow_map.create_view();

    default_spot_shadow_map = execute([&]() {
        auto desc         = GPUTextureDescriptor{};
        desc.label        = "forward_default_spot_shadow_map";
        desc.size         = {1, 1, 1};
        desc.array_layers = 1;
        desc.dimension    = GPUTextureDimension::x2D;
        desc.format       = GPUTextureFormat::DEPTH32FLOAT;
        desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
        return device.create_texture(desc);
    });
    {
        GPUTextureViewDescriptor svdesc{};
        svdesc.aspect            = GPUTextureAspect::DEPTH;
        svdesc.dimension         = GPUTextureViewDimension::x2D_ARRAY;
        svdesc.format            = GPUTextureFormat::DEPTH32FLOAT;
        svdesc.base_array_layer  = 0;
        svdesc.array_layer_count = 1;
        svdesc.base_mip_level    = 0;
        svdesc.mip_level_count   = 1;
        default_spot_shadow_view = default_spot_shadow_map.create_view(svdesc);
    }

    default_point_shadow_map = execute([&]() {
        auto desc         = GPUTextureDescriptor{};
        desc.label        = "forward_default_point_shadow_map";
        desc.size         = {1, 1, 1};
        desc.array_layers = 6;
        desc.dimension    = GPUTextureDimension::x2D;
        desc.format       = GPUTextureFormat::R32FLOAT;
        desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
        return device.create_texture(desc);
    });
    {
        GPUTextureViewDescriptor pvdesc{};
        pvdesc.aspect             = GPUTextureAspect::COLOR;
        pvdesc.dimension          = GPUTextureViewDimension::CUBE_ARRAY;
        pvdesc.format             = GPUTextureFormat::R32FLOAT;
        pvdesc.base_array_layer   = 0;
        pvdesc.array_layer_count  = 6;
        pvdesc.base_mip_level     = 0;
        pvdesc.mip_level_count    = 1;
        default_point_shadow_view = default_point_shadow_map.create_view(pvdesc);
    }

    default_spot_shadows_buffer = execute([&]() {
        auto desc  = GPUBufferDescriptor{};
        desc.label = "forward_default_spot_shadows_buffer";
        desc.size  = sizeof(GPUSpotShadowData);
        desc.usage = GPUBufferUsage::STORAGE;
        return device.create_buffer(desc);
    });

    default_material_params_buffer = execute([&]() {
        auto desc  = GPUBufferDescriptor{};
        desc.label = "forward_default_material_params_buffer";
        desc.size  = 64;
        desc.usage = GPUBufferUsage::STORAGE;
        return device.create_buffer(desc);
    });

    default_cluster_grid_buffer = execute([&]() {
        auto desc  = GPUBufferDescriptor{};
        desc.label = "forward_default_cluster_grid_buffer";
        desc.size  = sizeof(uint) * 2;
        desc.usage = GPUBufferUsage::STORAGE;
        return device.create_buffer(desc);
    });

    default_light_index_buffer = execute([&]() {
        auto desc  = GPUBufferDescriptor{};
        desc.label = "forward_default_light_index_buffer";
        desc.size  = sizeof(uint);
        desc.usage = GPUBufferUsage::STORAGE;
        return device.create_buffer(desc);
    });

    environment_sampler   = ctx.system_resources->samplers->get_linear_clamp();
    default_env_view      = ctx.system_resources->textures->get_environment_cubemap_view();
    default_brdf_lut_view = ctx.system_resources->textures->get_brdf_lut_view();

    execute([&]() {
        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "forward_default_env_transition_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);
        cmdbuf.resource_barrier(state_transition(default_shadow_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmdbuf.resource_barrier(state_transition(default_spot_shadow_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 1));
        cmdbuf.resource_barrier(state_transition(default_point_shadow_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 6));
        cmdbuf.submit();
        device.wait();
    });

    return valid();
}

void ForwardPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    mesh_pass.destroy();

    for (auto& [_, bundle] : variant_pipelines) {
        bundle.destroy();
    }
    variant_pipelines.clear();
    canonical_shader = {};
    canonical_model  = 0;

    shadow_sampler        = {};
    environment_sampler   = {};
    default_env_view      = {};
    default_brdf_lut_view = {};
    if (default_light_index_buffer.valid()) {
        default_light_index_buffer.destroy();
    }
    if (default_cluster_grid_buffer.valid()) {
        default_cluster_grid_buffer.destroy();
    }
    if (default_shadow_view.valid()) {
        default_shadow_view.destroy();
    }
    if (default_shadow_map.valid()) {
        default_shadow_map.destroy();
    }
    if (default_spot_shadow_view.valid()) {
        default_spot_shadow_view.destroy();
    }
    if (default_spot_shadow_map.valid()) {
        default_spot_shadow_map.destroy();
    }
    if (default_point_shadow_view.valid()) {
        default_point_shadow_view.destroy();
    }
    if (default_point_shadow_map.valid()) {
        default_point_shadow_map.destroy();
    }
    if (default_spot_shadows_buffer.valid()) {
        default_spot_shadows_buffer.destroy();
    }
    if (default_material_params_buffer.valid()) {
        default_material_params_buffer.destroy();
    }
    fallback_material_textures.destroy();
    material_textures = nullptr;

    pipeline_layout.destroy();
    device = {};
}

void ForwardPass::invalidate_pipelines(Optional<ShadingModelID> model_id, ResourceRetire* retire)
{
    if (model_id.has_value()) {
        if (auto it = variant_pipelines.find(*model_id); it != variant_pipelines.end()) {
            retire_pipeline_bundle(it->second, retire);
            variant_pipelines.erase(it);
        }
        return;
    }

    for (auto& [_, bundle] : variant_pipelines) {
        retire_pipeline_bundle(bundle, retire);
    }
    variant_pipelines.clear();
}

ForwardPass::ForwardPassUniforms ForwardPass::make_uniforms(
    const RenderView&     view,
    const RenderScene&    scene,
    const Matrix4x4&      light_vp,
    const GPUExtent2D&    extent,
    const FroxelGridDesc& froxel,
    uint                  cluster_grid_x,
    uint                  cluster_grid_y,
    uint                  cluster_grid_z,
    uint                  num_lights) const
{
    (void)num_lights;
    ForwardPassUniforms u{};
    u.proj                 = view.projection;
    u.view                 = view.view;
    u.inv_proj             = view.inv_projection;
    u.inv_view             = view.inv_view;
    float   exposure_scale = (view.exposure_scale > 0.0f) ? view.exposure_scale : (1.0f / (1.2f * 8192.0f));
    Vector3 sun_dir        = glm::normalize(Vector3(0.6f, 1.0f, 0.5f));
    Vector3 sun_color      = Vector3(1.0f);
    float   sun_intensity  = 0.0f;

    if (!scene.directional_lights.empty()) {
        const auto& light = scene.directional_lights[0];
        if (glm::length2(light.direction) > 1e-4f) {
            sun_dir = -glm::normalize(light.direction);
        }
        sun_color     = light.color;
        sun_intensity = std::max(light.intensity * exposure_scale, 0.0f);
    }

    u.pos_and_intensity = Vector4(view.camera_position, sun_intensity);
    u.sun_dir_and_pad   = Vector4(sun_dir, 0.0f);
    u.sun_color_and_pad = Vector4(sun_color, 0.0f);
    u.light_view_proj   = light_vp;

    if (froxel.grid_x > 0u && froxel.grid_y > 0u && froxel.grid_z > 0u) {
        u.froxel = FroxelGridUniforms::from_desc(froxel);
    } else {
        FroxelGridDesc fallback = FroxelGridDesc::from_extent(extent, view.near_plane, view.far_plane);
        fallback.grid_x         = cluster_grid_x;
        fallback.grid_y         = cluster_grid_y;
        fallback.grid_z         = cluster_grid_z;
        u.froxel                = FroxelGridUniforms::from_desc(fallback);
    }

    for (size_t i = 0; i < 9; ++i) {
        u.env_sh[i] = scene.env_sh[i];
    }
    return u;
}

GPURenderPipeline ForwardPass::get_or_create_pipeline(ShadingModelID shading_model_id)
{
    auto it = variant_pipelines.find(shading_model_id);
    if (it != variant_pipelines.end() && it->second.valid()) {
        return it->second;
    }

    if (shading_model_id == 0) {
        return {};
    }
    // Consume the specialization used for layout creation on its first draw.
    ShaderAsset shader;
    if (shading_model_id == canonical_model) {
        shader          = std::move(canonical_shader);
        canonical_model = 0;
    } else {
        auto model_info = ShadingModelRegistry::get_model(shading_model_id);
        if (!model_info) return {};
        auto variant = MaterialShaderCompiler::specialize_asset(
            compiler, shader_cache, file_loader, resolve_compile_target(CompileTarget::AUTO, device.backend()),
            MaterialPassKind::FORWARD, *model_info);
        if (!variant) return {};
        shader = std::move(*variant);
    }

    auto vshader = execute([&]() -> GPUShaderModule {
        auto code = shader.find_blob("vsmain");
        if (!code) return {};
        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = "forward_vertex_shader";
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        return device.create_shader_module(sdesc);
    });

    auto fshader = execute([&]() -> GPUShaderModule {
        auto code = shader.find_blob("fsmain");
        if (!code) return {};
        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = "forward_fragment_shader";
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        return device.create_shader_module(sdesc);
    });

    if (!vshader.valid() || !fshader.valid()) {
        return {};
    }

    RenderPipelineBundle bundle{};
    bundle.shaders.push_back(vshader);
    bundle.shaders.push_back(fshader);

    bundle.pipeline = execute([&]() {
        Vector<GPUColorTargetState> targets;

        auto color_target         = GPUColorTargetState{};
        color_target.format       = cached_color_format;
        color_target.blend_enable = false;
        targets.push_back(color_target);

        auto pdesc                              = GPURenderPipelineDescriptor{};
        pdesc.layout                            = pipeline_layout.layout;
        pdesc.primitive.cull_mode               = GPUCullMode::BACK;
        pdesc.primitive.topology                = GPUPrimitiveTopology::TRIANGLE_LIST;
        pdesc.primitive.front_face              = GPUFrontFace::CCW;
        pdesc.primitive.strip_index_format      = GPUIndexFormat::UINT32;
        pdesc.depth_stencil.depth_compare       = GPUCompareFunction::LESS_EQUAL;
        pdesc.depth_stencil.depth_write_enabled = true;
        pdesc.depth_stencil.format              = cached_depth_format;
        pdesc.multisample.count                 = 1;
        pdesc.vertex.module                     = vshader;
        pdesc.vertex.buffers                    = {};
        pdesc.vertex.entry_point                = "vsmain";
        pdesc.fragment.module                   = fshader;
        pdesc.fragment.entry_point              = "fsmain";
        pdesc.fragment.targets                  = targets;
        return device.create_render_pipeline(pdesc);
    });

    if (bundle.pipeline.valid()) {
        auto pipe                           = bundle.pipeline;
        variant_pipelines[shading_model_id] = std::move(bundle);
        return pipe;
    }

    bundle.destroy();
    return {};
}

ForwardPassData ForwardPass::add(
    FrameGraphBuilder&       builder,
    const ForwardPassParams& params)
{
    ForwardPassData out{};
    out.color_target = params.color_target;
    out.depth_target = params.depth_target;

    if (!params.color_target.valid() || params.extent.width == 0 || params.extent.height == 0) {
        return out;
    }

    auto forward_uniforms = make_uniforms(
        params.view,
        params.scene,
        params.light_view_proj,
        params.extent,
        params.froxel,
        params.cluster_grid_x,
        params.cluster_grid_y,
        params.cluster_grid_z,
        params.num_lights);

    // prepare sorted and batched mesh commands via an isolated MeshPass per invocation
    // (shares GeometryBindGroupCache while keeping multiple ForwardPass::add calls per frame independent)
    auto pass_meshes = make_ref<MeshPass>();
    if (pipeline_layout.bind_group_layouts.size() > 1) {
        pass_meshes->init(device, pipeline_layout.bind_group_layouts[1], mesh_pass.get_geometry_cache());
    }
    pass_meshes->prepare(
        device,
        params.scene,
        params.view,
        [this](const MeshPrimitive& mesh) -> GPURenderPipeline {
            return get_or_create_pipeline(mesh.shading_model_id);
        },
        params.visible_mesh_indices,
        params.has_visibility);

    Vector<uint8_t> material_params_bytes;
    Vector<uint>    params_offsets;
    const usize     mesh_count = params.has_visibility ? params.visible_mesh_indices.size() : params.scene.meshes.size();
    params_offsets.reserve(mesh_count);
    for (usize idx_pos = 0; idx_pos < mesh_count; ++idx_pos) {
        const uint mesh_idx = params.has_visibility ? params.visible_mesh_indices[idx_pos] : static_cast<uint>(idx_pos);
        if (mesh_idx >= static_cast<uint>(params.scene.meshes.size())) {
            continue;
        }
        const auto& mesh = params.scene.meshes[mesh_idx];
        if (!mesh.packed_params.empty()) {
            params_offsets.push_back(
                MaterialShaderCompiler::append_packed_params(mesh.packed_params, material_params_bytes));
        } else {
            params_offsets.push_back(
                MaterialShaderCompiler::pack_material_params(mesh.shading_model_id, mesh.material_params, material_params_bytes));
        }
    }
    pass_meshes->set_params_offsets(params_offsets);

    return builder.add_pass<ForwardPassData>(
        "ForwardPass",
        [&](ForwardPassData& data, FrameGraphPassBuilder& pass_builder) {
            auto depth_h = params.depth_target;
            if (!depth_h.valid()) {
                auto depth_desc   = GPUTextureDescriptor{};
                depth_desc.label  = "forward_transient_depth";
                depth_desc.size   = {params.extent.width, params.extent.height, 1};
                depth_desc.format = params.depth_format;
                depth_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                depth_h           = pass_builder.create<FrameGraphTexture>(depth_desc);
            }

            data.color_target = pass_builder.render(params.color_target);
            data.depth_target = pass_builder.render(depth_h);
            if (params.shadow_map.valid()) {
                data.shadow_map = pass_builder.sample(params.shadow_map);
            }
            if (params.spot_shadow_maps.valid()) {
                data.spot_shadow_maps = pass_builder.sample(params.spot_shadow_maps);
            }
            if (params.point_shadow_cubes.valid()) {
                data.point_shadow_cubes = pass_builder.sample(params.point_shadow_cubes);
            }
            if (params.cluster_grid_buffer.valid()) {
                data.cluster_grid_buffer = pass_builder.read(params.cluster_grid_buffer);
            }
            if (params.light_index_list.valid()) {
                data.light_index_list = pass_builder.read(params.light_index_list);
            }
            data.draw_calls         = pass_meshes->get_draw_call_count();
            data.triangles_rendered = pass_meshes->get_triangle_count();
        },
        [this, forward_uniforms, params, pass_meshes, material_params_bytes = std::move(material_params_bytes)](const ForwardPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }

            auto color_tex = resources.get<FrameGraphTexture>(data.color_target);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_target);
            if (!color_tex || !depth_tex) {
                return;
            }

            GPUTextureViewHandle s_view = default_shadow_view.handle;
            if (data.shadow_map.valid()) {
                if (auto shadow_tex = resources.get<FrameGraphTexture>(data.shadow_map)) {
                    s_view = shadow_tex->view;
                }
            }

            GPUBufferHandle grid_buf_h  = default_cluster_grid_buffer.handle;
            GPUBufferHandle index_buf_h = default_light_index_buffer.handle;

            if (data.cluster_grid_buffer.valid()) {
                if (auto b = resources.get<FrameGraphBuffer>(data.cluster_grid_buffer)) {
                    grid_buf_h = b->buffer;
                }
            }
            if (data.light_index_list.valid()) {
                if (auto b = resources.get<FrameGraphBuffer>(data.light_index_list)) {
                    index_buf_h = b->buffer;
                }
            }

            auto active_lights = params.lights_slice;
            if (!active_lights.valid() && ctx->scene_lighting && ctx->scene_lighting->lights_slice.valid()) {
                active_lights = ctx->scene_lighting->lights_slice;
            }
            if (!active_lights.valid() && ctx->arena) {
                SceneLighting sl{};
                sl.init(params.scene, *ctx->arena, ctx->device);
                active_lights = sl.lights_slice;
            }

            GPUTextureViewHandle env_view = default_env_view;
            if (params.environment_map.valid()) {
                env_view = params.environment_map;
            } else if (params.scene.environment_map.valid()) {
                env_view = params.scene.environment_map;
            }

            GPUTextureViewHandle brdf_view = default_brdf_lut_view;
            if (params.brdf_lut.valid()) {
                brdf_view = params.brdf_lut;
            }

            auto u_slice = ctx->create_uniform(forward_uniforms);

            GPUTextureViewHandle spot_view  = default_spot_shadow_view.handle;
            GPUTextureViewHandle point_view = default_point_shadow_view.handle;
            GPUBufferSlice       spot_slice{};
            if (params.shadow_pass) {
                if (data.spot_shadow_maps.valid() && params.shadow_pass->get_spot_array_view().valid()) {
                    spot_view = params.shadow_pass->get_spot_array_view();
                }
                if (data.point_shadow_cubes.valid() && params.shadow_pass->get_point_cube_view().valid()) {
                    point_view = params.shadow_pass->get_point_cube_view();
                }
                spot_slice = params.shadow_pass->get_spot_shadows_slice();
            }

            auto active_frame = params.frame_slice;
            if (!active_frame.valid() && ctx->frame_uniforms && ctx->frame_uniforms->valid()) {
                active_frame = ctx->frame_uniforms->slice;
            }
            if (!active_frame.valid()) {
                const bool              has_override_time = (params.time.total_time != 0.0f || params.time.delta_time != 0.0f || params.time.frame_index != 0);
                const FrameTimeContext& ft                = has_override_time ? params.time : params.scene.time;
                active_frame                              = ctx->create_uniform(FrameUniformsData::from_time(ft));
            }

            Array<GPUBindGroupEntry, 14> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = s_view;

            entries[2].type    = GPUResourceType::SAMPLER;
            entries[2].binding = 2;
            entries[2].sampler = shadow_sampler;

            entries[3].type          = GPUResourceType::BUFFER;
            entries[3].binding       = 3;
            entries[3].buffer.buffer = grid_buf_h;
            entries[3].buffer.offset = 0;
            entries[3].buffer.size   = 0;

            entries[4].type          = GPUResourceType::BUFFER;
            entries[4].binding       = 4;
            entries[4].buffer.buffer = index_buf_h;
            entries[4].buffer.offset = 0;
            entries[4].buffer.size   = 0;

            entries[5].type    = GPUResourceType::BUFFER;
            entries[5].binding = 5;
            entries[5].buffer  = active_lights;

            entries[6].type    = GPUResourceType::TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = env_view;

            entries[7].type    = GPUResourceType::TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = brdf_view;

            entries[8].type    = GPUResourceType::SAMPLER;
            entries[8].binding = 8;
            entries[8].sampler = environment_sampler;

            entries[9].type    = GPUResourceType::TEXTURE;
            entries[9].binding = 9;
            entries[9].texture = spot_view;

            entries[10].type    = GPUResourceType::TEXTURE;
            entries[10].binding = 10;
            entries[10].texture = point_view;

            entries[11].type    = GPUResourceType::BUFFER;
            entries[11].binding = 11;
            if (spot_slice.valid()) {
                entries[11].buffer = spot_slice;
            } else {
                entries[11].buffer.buffer = default_spot_shadows_buffer.handle;
                entries[11].buffer.offset = 0;
                entries[11].buffer.size   = sizeof(GPUSpotShadowData);
            }

            entries[12].type    = GPUResourceType::BUFFER;
            entries[12].binding = 12;
            if (!material_params_bytes.empty()) {
                entries[12].buffer = ctx->create_uniform(material_params_bytes.data(), material_params_bytes.size(), 16);
            } else {
                entries[12].buffer.buffer = default_material_params_buffer.handle;
                entries[12].buffer.offset = 0;
                entries[12].buffer.size   = 64;
            }

            entries[13].type    = GPUResourceType::BUFFER;
            entries[13].binding = 13;
            entries[13].buffer  = active_frame;

            auto bg_desc = GPUBindGroupDescriptor{};
            if (!pipeline_layout.bind_group_layouts.empty()) {
                bg_desc.layout = pipeline_layout.bind_group_layouts[0];
            }
            bg_desc.entries = entries;
            auto pass_bg    = ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = color_tex->view;
            color_attachment.clear_value = GPUColor{params.scene.clear_color.r, params.scene.clear_color.g, params.scene.clear_color.b, params.scene.clear_color.a};
            color_attachment.load_op     = params.color_load_op;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto depth_attachment              = GPURenderPassDepthStencilAttachment{};
            depth_attachment.view              = depth_tex->view;
            depth_attachment.depth_clear_value = 1.0f;
            depth_attachment.depth_load_op     = params.depth_load_op;
            depth_attachment.depth_store_op    = GPUStoreOp::STORE;

            auto pass_desc                     = GPURenderPassDescriptor{};
            pass_desc.color_attachments        = color_attachment;
            pass_desc.depth_stencil_attachment = depth_attachment;

            auto command = ctx->cmdlist;
            command.begin_render_pass(pass_desc);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(params.extent.width), static_cast<float>(params.extent.height));
            command.set_scissor_rect(0, 0, params.extent.width, params.extent.height);

            // delegate all mesh draws and state transitions to MeshPass with pass camera bind group (Set 0)
            // and engine-wide bindless material texture table (Set 2)
            GPUResourceTable mat_tex_table = params.scene.material_textures_table.valid()
                                                 ? params.scene.material_textures_table
                                                 : material_textures->get_resource_table();
            pass_meshes->draw(command, pass_bg, params.indirect_buffer, mat_tex_table);

            command.end_render_pass();
        });
}
