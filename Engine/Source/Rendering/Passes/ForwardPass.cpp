#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

bool ForwardPass::init(
    GPUDevice                   dev,
    Compiler                    in_compiler,
    GPUTextureFormat            color_format,
    GPUTextureFormat            depth_format,
    const Path&                 shaders_root,
    Ref<GeometryBindGroupCache> cache)
{
    if (valid()) {
        if (cached_color_format == color_format && cached_depth_format == depth_format) {
            return true;
        }
        destroy();
    }

    device              = dev;
    compiler            = in_compiler;
    cached_color_format = color_format;
    cached_depth_format = depth_format;

    // reflect canonical pass layout from a specialized MaterialShader pass
    auto standard_info = ShadingModelRegistry::get_model(BuiltinShadingModels::STANDARD);
    if (!standard_info) {
        return false;
    }
    auto canonical_mod = MaterialShaderCompiler::specialize_pass(compiler, MaterialPassKind::FORWARD, *standard_info);
    if (!canonical_mod) {
        return false;
    }
    auto refl = compiler.reflect({
        {*canonical_mod, "vsmain"},
        {*canonical_mod, "fsmain"},
    });
    if (!refl) {
        return false;
    }

    if (!default_material_textures.init(device)) {
        return false;
    }

    ReflectedPipelineLayout layout{};
    if (auto bg_layouts = (*refl)->get_bind_group_layouts()) {
        for (usize i = 0; i < bg_layouts->size(); ++i) {
            if (i == 2) {
                continue;
            }
            layout.bind_group_layouts.push_back(device.create_bind_group_layout((*bg_layouts)[i]));
        }
    }
    layout.immediate_size = (*refl)->get_immediate_size().value_or(0);
    {
        Vector<GPUBindGroupLayoutHandle> bgl_handles;
        bgl_handles.reserve(layout.bind_group_layouts.size() + 1);
        for (const auto& bgl : layout.bind_group_layouts) {
            bgl_handles.push_back(bgl.handle);
        }
        bgl_handles.push_back(default_material_textures.get_layout());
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
        mesh_pass.init(device, pipeline_layout.bind_group_layouts[1], cache);
    }

    shadow_sampler = execute([&]() {
        auto desc           = GPUSamplerDescriptor{};
        desc.label          = "forward_shadow_sampler";
        desc.min_filter     = GPUFilterMode::NEAREST;
        desc.mag_filter     = GPUFilterMode::NEAREST;
        desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        return device.create_sampler(desc);
    });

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

    environment_sampler = execute([&]() {
        auto desc           = GPUSamplerDescriptor{};
        desc.label          = "forward_environment_sampler";
        desc.min_filter     = GPUFilterMode::LINEAR;
        desc.mag_filter     = GPUFilterMode::LINEAR;
        desc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
        desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
        return device.create_sampler(desc);
    });

    default_env_map = execute([&]() {
        auto desc            = GPUTextureDescriptor{};
        desc.label           = "forward_default_env_map";
        desc.size            = {1, 1, 1};
        desc.dimension       = GPUTextureDimension::x2D;
        desc.array_layers    = 6;
        desc.format          = GPUTextureFormat::RGBA16FLOAT;
        desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        desc.mip_level_count = 1;
        return device.create_texture(desc);
    });
    GPUTextureViewDescriptor env_vdesc{};
    env_vdesc.aspect            = GPUTextureAspect::COLOR;
    env_vdesc.dimension         = GPUTextureViewDimension::CUBE;
    env_vdesc.format            = GPUTextureFormat::RGBA16FLOAT;
    env_vdesc.base_array_layer  = 0;
    env_vdesc.array_layer_count = 6;
    env_vdesc.base_mip_level    = 0;
    env_vdesc.mip_level_count   = 1;
    default_env_view            = default_env_map.create_view(env_vdesc);

    default_brdf_lut      = execute([&]() {
        auto desc            = GPUTextureDescriptor{};
        desc.label           = "forward_default_brdf_lut";
        desc.size            = {1, 1, 1};
        desc.dimension       = GPUTextureDimension::x2D;
        desc.format          = GPUTextureFormat::RGBA16FLOAT;
        desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        desc.mip_level_count = 1;
        return device.create_texture(desc);
    });
    default_brdf_lut_view = default_brdf_lut.create_view();

    execute([&]() {
        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "forward_default_env_transition_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);
        cmdbuf.resource_barrier(state_transition(default_env_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 6));
        cmdbuf.resource_barrier(state_transition(default_brdf_lut, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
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

    if (shadow_sampler.valid()) {
        shadow_sampler.destroy();
    }
    if (environment_sampler.valid()) {
        environment_sampler.destroy();
    }
    if (default_env_view.valid()) {
        default_env_view.destroy();
    }
    if (default_env_map.valid()) {
        default_env_map.destroy();
    }
    if (default_brdf_lut_view.valid()) {
        default_brdf_lut_view.destroy();
    }
    if (default_brdf_lut.valid()) {
        default_brdf_lut.destroy();
    }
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
    default_material_textures.destroy();

    pipeline_layout.destroy();
    device = {};
}

ForwardPass::ForwardPassUniforms ForwardPass::make_uniforms(
    const RenderView&  view,
    const RenderScene& scene,
    const Matrix4x4&   light_vp,
    const GPUExtent2D& extent,
    uint               cluster_grid_x,
    uint               cluster_grid_y,
    uint               cluster_grid_z,
    uint               num_lights) const
{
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

    float near_p = view.near_plane > 0.0f ? view.near_plane : 0.1f;
    float far_p  = view.far_plane > near_p ? view.far_plane : 100.0f;

    u.cluster_params = Vector4(
        static_cast<float>(extent.width),
        static_cast<float>(extent.height),
        near_p,
        far_p);

    u.cluster_dims = Vector4(
        static_cast<float>(cluster_grid_x),
        static_cast<float>(cluster_grid_y),
        static_cast<float>(cluster_grid_z),
        static_cast<float>(num_lights));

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

    auto model_info = ShadingModelRegistry::get_model(shading_model_id);
    if (!model_info) {
        model_info = ShadingModelRegistry::get_model(BuiltinShadingModels::STANDARD);
    }
    if (!model_info) {
        return {};
    }

    auto compiled_module = MaterialShaderCompiler::specialize_pass(compiler, MaterialPassKind::FORWARD, *model_info);
    if (!compiled_module) {
        return {};
    }

    String entry_point = "fsmain";

    auto vshader = execute([&]() -> GPUShaderModule {
        auto code = (*compiled_module)->get_shader_blob("vsmain");
        if (!code) return {};
        auto sdesc  = GPUShaderModuleDescriptor{};
        sdesc.label = "forward_vertex_shader";
        sdesc.data  = code->data;
        sdesc.size  = code->size;
        return device.create_shader_module(sdesc);
    });

    auto fshader = execute([&]() -> GPUShaderModule {
        auto code = (*compiled_module)->get_shader_blob(entry_point.c_str());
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
        pdesc.fragment.entry_point              = entry_point.c_str();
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
            ShadingModelID model_id = mesh.shading_model_id != 0
                                          ? mesh.shading_model_id
                                          : BuiltinShadingModels::STANDARD;
            return get_or_create_pipeline(model_id);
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
            ShadingModelID model_id = mesh.shading_model_id != 0
                                          ? mesh.shading_model_id
                                          : BuiltinShadingModels::STANDARD;
            params_offsets.push_back(
                MaterialShaderCompiler::pack_material_params(model_id, mesh.material_params, material_params_bytes));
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

            GPUTextureViewHandle env_view = default_env_view.handle;
            if (params.environment_map.valid()) {
                env_view = params.environment_map;
            } else if (params.scene.environment_map.valid()) {
                env_view = params.scene.environment_map;
            }

            GPUTextureViewHandle brdf_view = default_brdf_lut_view.handle;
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

            Array<GPUBindGroupEntry, 13> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = s_view;

            entries[2].type    = GPUResourceType::SAMPLER;
            entries[2].binding = 2;
            entries[2].sampler = shadow_sampler.handle;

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
            entries[8].sampler = environment_sampler.handle;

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
                                                 : default_material_textures.get_resource_table();
            pass_meshes->draw(command, pass_bg, params.indirect_buffer, mat_tex_table);

            command.end_render_pass();
        });
}
