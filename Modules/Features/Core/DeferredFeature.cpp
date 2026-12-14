#include <Lyra/Compiler.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>

using namespace lyra;

struct alignas(16) DeferredCameraUniforms
{
    Matrix4x4 proj;
    Matrix4x4 view;
    Matrix4x4 inv_proj;
    Matrix4x4 inv_view;
    Vector4   pos_and_intensity;
    Vector4   sun_dir_and_pad;
    Vector4   sun_color_and_pad;
    Matrix4x4 light_view_proj = Matrix4x4(1.0f);
    Vector4   cluster_params;
    Vector4   cluster_dims;
    Vector4   env_sh[9];
};

static_assert(sizeof(DeferredCameraUniforms) == 544, "DeferredCameraUniforms must be 544 bytes");
static_assert(alignof(DeferredCameraUniforms) == 16, "DeferredCameraUniforms must be 16-byte aligned");

void DeferredFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE, &DeferredFeature::execute>(*this);
}

bool DeferredFeature::init(GPUDevice in_device, Compiler in_compiler, ShaderCache*, FileLoader*)
{
    device   = in_device;
    compiler = in_compiler;

    if (!RHI::api() || !compiler.handle.valid()) {
        return false;
    }

    if (!gbuffer_pass.init(device, compiler, cached_depth_format)) {
        return false;
    }

        fallback_culling_pass.init(device, compiler);

        auto module = lyra::execute([&]() {
            auto desc   = CompileDescriptor{};
            desc.module = "deferred_lighting";
            desc.path   = "sys://Shaders/Deferred/DeferredLighting.slang";
            desc.source = nullptr;
            return compiler.compile(desc);
        });

        if (!module) {
            return false;
        }

        auto reflection = compiler.reflect({
            {*module, "vsmain"},
            {*module, "fsmain"},
        });

        if (!reflection) {
            return false;
        }

        vshader = lyra::execute([&]() {
            auto code = (*module)->get_shader_blob("vsmain");
            if (!code) return GPUShaderModule{};
            auto desc  = GPUShaderModuleDescriptor{};
            desc.label = "deferred_lighting_vs";
            desc.data  = code->data;
            desc.size  = code->size;
            return device.create_shader_module(desc);
        });

        fshader = lyra::execute([&]() {
            auto code = (*module)->get_shader_blob("fsmain");
            if (!code) return GPUShaderModule{};
            auto desc  = GPUShaderModuleDescriptor{};
            desc.label = "deferred_lighting_fs";
            desc.data  = code->data;
            desc.size  = code->size;
            return device.create_shader_module(desc);
        });

        blayouts.clear();
        if (auto bg_layouts = (*reflection)->get_bind_group_layouts()) {
            for (auto& bdesc : *bg_layouts) {
                blayouts.push_back(device.create_bind_group_layout(bdesc));
            }
        }

        lighting_playout = lyra::execute([&]() {
            auto pdesc               = GPUPipelineLayoutDescriptor{};
            pdesc.bind_group_layouts = blayouts;
            pdesc.immediate_size     = (*reflection)->get_immediate_size().value_or(0);
            return device.create_pipeline_layout(pdesc);
        });

        lighting_pipeline = lyra::execute([&]() {
            Vector<GPUColorTargetState> rstates(1);
            rstates[0].format       = GPUTextureFormat::RGBA16FLOAT;
            rstates[0].blend_enable = false;

            auto pdesc                         = GPURenderPipelineDescriptor{};
            pdesc.layout                       = lighting_playout;
            pdesc.primitive.cull_mode          = GPUCullMode::NONE;
            pdesc.primitive.topology           = GPUPrimitiveTopology::TRIANGLE_LIST;
            pdesc.primitive.front_face         = GPUFrontFace::CCW;
            pdesc.primitive.strip_index_format = GPUIndexFormat::UINT32;
            pdesc.multisample.count            = 1;
            pdesc.vertex.module                = vshader;
            pdesc.vertex.buffers               = {};
            pdesc.vertex.entry_point           = "vsmain";
            pdesc.fragment.module              = fshader;
            pdesc.fragment.targets             = rstates;
            pdesc.fragment.entry_point         = "fsmain";
            return device.create_render_pipeline(pdesc);
        });

        shadow_sampler = lyra::execute([&]() {
            auto sdesc           = GPUSamplerDescriptor{};
            sdesc.label          = "deferred_shadow_sampler";
            sdesc.min_filter     = GPUFilterMode::NEAREST;
            sdesc.mag_filter     = GPUFilterMode::NEAREST;
            sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
            sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
            return device.create_sampler(sdesc);
        });

        default_shadow_map  = lyra::execute([&]() {
            auto sdesc   = GPUTextureDescriptor{};
            sdesc.label  = "deferred_default_shadow_map";
            sdesc.size   = {1, 1, 1};
            sdesc.format = GPUTextureFormat::DEPTH32FLOAT;
            sdesc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            return device.create_texture(sdesc);
        });
        default_shadow_view = default_shadow_map.create_view();

        default_spot_shadow_map = lyra::execute([&]() {
            auto sdesc         = GPUTextureDescriptor{};
            sdesc.label        = "deferred_default_spot_shadow_map";
            sdesc.size         = {1, 1, 1};
            sdesc.array_layers = 1;
            sdesc.dimension    = GPUTextureDimension::x2D;
            sdesc.format       = GPUTextureFormat::DEPTH32FLOAT;
            sdesc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            return device.create_texture(sdesc);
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

        default_point_shadow_map = lyra::execute([&]() {
            auto sdesc         = GPUTextureDescriptor{};
            sdesc.label        = "deferred_default_point_shadow_map";
            sdesc.size         = {1, 1, 1};
            sdesc.array_layers = 6;
            sdesc.dimension    = GPUTextureDimension::x2D;
            sdesc.format       = GPUTextureFormat::R32FLOAT;
            sdesc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            return device.create_texture(sdesc);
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

        default_spot_shadows_buffer = lyra::execute([&]() {
            auto bdesc  = GPUBufferDescriptor{};
            bdesc.label = "deferred_default_spot_shadows_buffer";
            bdesc.size  = sizeof(GPUSpotShadowData);
            bdesc.usage = GPUBufferUsage::STORAGE;
            return device.create_buffer(bdesc);
        });

        environment_sampler = lyra::execute([&]() {
            auto sdesc           = GPUSamplerDescriptor{};
            sdesc.label          = "deferred_environment_sampler";
            sdesc.min_filter     = GPUFilterMode::LINEAR;
            sdesc.mag_filter     = GPUFilterMode::LINEAR;
            sdesc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
            sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
            sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
            sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
            return device.create_sampler(sdesc);
        });

        default_env_map = lyra::execute([&]() {
            auto desc            = GPUTextureDescriptor{};
            desc.label           = "deferred_default_env_map";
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

        default_brdf_lut      = lyra::execute([&]() {
            auto desc            = GPUTextureDescriptor{};
            desc.label           = "deferred_default_brdf_lut";
            desc.size            = {1, 1, 1};
            desc.dimension       = GPUTextureDimension::x2D;
            desc.format          = GPUTextureFormat::RGBA16FLOAT;
            desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
            desc.mip_level_count = 1;
            return device.create_texture(desc);
        });
        default_brdf_lut_view = default_brdf_lut.create_view();

        lyra::execute([&]() {
            auto cmd_desc  = GPUCommandBufferDescriptor{};
            cmd_desc.label = "deferred_default_env_transition_cmd";
            cmd_desc.queue = GPUQueueType::DEFAULT;
            auto cmdbuf    = device.create_command_buffer(cmd_desc);
            cmdbuf.resource_barrier(state_transition(default_env_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 6));
            cmdbuf.resource_barrier(state_transition(default_brdf_lut, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
            cmdbuf.resource_barrier(state_transition(default_spot_shadow_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 1));
            cmdbuf.resource_barrier(state_transition(default_point_shadow_map, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING), 0, 6));
            cmdbuf.submit();
            device.wait();
        });

    return gbuffer_pass.valid() && lighting_pipeline.valid();
}

void DeferredFeature::shutdown()
{
    if (device.valid()) {
        device.wait();
    }

    gbuffer_pass.destroy();
    fallback_culling_pass.destroy();

    if (shadow_sampler.valid()) shadow_sampler.destroy();
    if (default_shadow_view.valid()) default_shadow_view.destroy();
    if (default_shadow_map.valid()) default_shadow_map.destroy();
    if (default_spot_shadow_view.valid()) default_spot_shadow_view.destroy();
    if (default_spot_shadow_map.valid()) default_spot_shadow_map.destroy();
    if (default_point_shadow_view.valid()) default_point_shadow_view.destroy();
    if (default_point_shadow_map.valid()) default_point_shadow_map.destroy();
    if (default_spot_shadows_buffer.valid()) default_spot_shadows_buffer.destroy();
    if (environment_sampler.valid()) environment_sampler.destroy();
    if (default_env_view.valid()) default_env_view.destroy();
    if (default_env_map.valid()) default_env_map.destroy();
    if (default_brdf_lut_view.valid()) default_brdf_lut_view.destroy();
    if (default_brdf_lut.valid()) default_brdf_lut.destroy();

    if (lighting_pipeline.valid()) lighting_pipeline.destroy();
    if (lighting_playout.valid()) lighting_playout.destroy();
    if (fshader.valid()) fshader.destroy();
    if (vshader.valid()) vshader.destroy();
    blayouts.clear();
}

void DeferredFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled || !valid()) {
        return;
    }

    auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
    if (!targets) {
        return;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    RenderView view    = ctx.view;
    view.render_extent = extent;

    auto* shadows = ctx.frame_data ? ctx.frame_data->try_get<ShadowTargets>() : nullptr;
    auto* culling = ctx.frame_data ? ctx.frame_data->try_get<LightCullingTargets>() : nullptr;

    LightCullingTargets fallback_culling{};
    if (!culling || !culling->cluster_grid_buffer.valid() || !culling->light_index_list.valid()) {
        if (!fallback_culling_pass.valid()) {
            return;
        }
        GPUBufferSlice in_lights = ctx.scene_lighting ? ctx.scene_lighting->lights_slice : GPUBufferSlice{};
        auto           c_data    = fallback_culling_pass.add(ctx.builder, view, ctx.scene, in_lights);
        fallback_culling         = LightCullingTargets{
                    .cluster_grid_buffer = c_data.cluster_grid_buffer,
                    .light_index_list    = c_data.light_index_list,
                    .lights_slice        = in_lights.valid() ? in_lights : fallback_culling_pass.get_lights_slice(),
                    .cluster_grid_x      = c_data.cluster_grid_x,
                    .cluster_grid_y      = c_data.cluster_grid_y,
                    .cluster_grid_z      = c_data.cluster_grid_z,
                    .num_lights          = ctx.scene_lighting ? ctx.scene_lighting->total_light_count
                                                              : static_cast<uint>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size()),
        };
        culling = &fallback_culling;
    }

    FrameGraphHandle<FrameGraphTexture> shadow_map_h   = shadows ? shadows->shadow_map_array : FrameGraphHandle<FrameGraphTexture>{};
    FrameGraphHandle<FrameGraphTexture> spot_shadow_h  = shadows ? shadows->spot_shadow_maps : FrameGraphHandle<FrameGraphTexture>{};
    FrameGraphHandle<FrameGraphTexture> point_shadow_h = shadows ? shadows->point_shadow_cubes : FrameGraphHandle<FrameGraphTexture>{};

    // 1. G-Buffer pass
    const CullResult* vis = ctx.frame_data ? ctx.frame_data->try_get<CullResult>() : nullptr;
    if (!vis && ctx.render_world && ctx.frame_arena) {
        vis = ctx.publish<CullResult>(ctx.cull().frustum(ctx.view).execute(ctx.frame_arena));
    }
    auto gbuffer = gbuffer_pass.add(
        ctx.builder,
        view,
        ctx.scene,
        extent,
        vis ? vis->mesh_indices : View<uint>{},
        vis != nullptr);

    DeferredCameraUniforms camera_uniforms{};
    camera_uniforms.proj     = view.projection;
    camera_uniforms.view     = view.view;
    camera_uniforms.inv_proj = view.inv_projection;
    camera_uniforms.inv_view = view.inv_view;
    float   exposure_scale   = (view.exposure_scale > 0.0f) ? view.exposure_scale : (1.0f / (1.2f * 8192.0f));
    Vector3 sun_dir          = glm::normalize(Vector3(0.5f, 1.0f, 0.3f));
    Vector3 sun_color        = Vector3(1.0f);
    float   sun_intensity    = 0.0f;

    if (!ctx.scene.directional_lights.empty()) {
        const auto& light = ctx.scene.directional_lights[0];
        if (glm::length2(light.direction) > 1e-4f) {
            sun_dir = -glm::normalize(light.direction);
        }
        sun_color     = light.color;
        sun_intensity = std::max(light.intensity * exposure_scale, 0.0f);
    }

    camera_uniforms.pos_and_intensity = Vector4(view.camera_position, sun_intensity);
    camera_uniforms.sun_dir_and_pad   = Vector4(sun_dir, 0.0f);
    camera_uniforms.sun_color_and_pad = Vector4(sun_color, 0.0f);
    camera_uniforms.light_view_proj   = shadows ? shadows->light_view_proj : Matrix4x4(1.0f);

    float near_p                   = (view.near_plane > 0.0f) ? view.near_plane : 0.1f;
    float far_p                    = (view.far_plane > near_p) ? view.far_plane : 100.0f;
    camera_uniforms.cluster_params = Vector4(
        static_cast<float>(extent.width),
        static_cast<float>(extent.height),
        near_p,
        far_p);
    camera_uniforms.cluster_dims = Vector4(
        static_cast<float>(culling->cluster_grid_x),
        static_cast<float>(culling->cluster_grid_y),
        static_cast<float>(culling->cluster_grid_z),
        static_cast<float>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size()));
    for (size_t i = 0; i < 9; ++i) {
        camera_uniforms.env_sh[i] = ctx.scene.env_sh[i];
    }

    // 2. Deferred lighting composition pass
    struct DeferredLightingPassData
    {
        FrameGraphHandle<FrameGraphTexture> albedo;
        FrameGraphHandle<FrameGraphTexture> normal;
        FrameGraphHandle<FrameGraphTexture> emissive;
        FrameGraphHandle<FrameGraphTexture> shading_model;
        FrameGraphHandle<FrameGraphTexture> depth;
        FrameGraphHandle<FrameGraphTexture> shadow_map;
        FrameGraphHandle<FrameGraphTexture> spot_shadow_maps;
        FrameGraphHandle<FrameGraphTexture> point_shadow_cubes;
        FrameGraphHandle<FrameGraphBuffer>  cluster_grid;
        FrameGraphHandle<FrameGraphBuffer>  light_index_list;
        FrameGraphHandle<FrameGraphTexture> lit_output;
        GPUTextureViewHandle                environment_map;
    };

    auto*                bg_state        = ctx.frame_data ? ctx.frame_data->try_get<BackgroundState>() : nullptr;
    const bool           has_existing_bg = targets->color.valid() && bg_state && !bg_state->needs_color_clear;
    auto                 existing_color  = targets->color;
    const ShadowMapPass* shadow_pass_ptr = shadows ? shadows->shadow_pass : nullptr;
    GPUTextureViewHandle spot_view_h     = shadows ? shadows->spot_array_view : GPUTextureViewHandle{};
    GPUTextureViewHandle point_view_h    = shadows ? shadows->point_cube_view : GPUTextureViewHandle{};
    GPUBufferSlice       spot_slice_in   = shadows ? shadows->spot_shadows_slice : GPUBufferSlice{};
    GPUBufferSlice       lights_slice_in = culling->lights_slice;

    auto lighting_data = ctx.builder.add_pass<DeferredLightingPassData>(
        "DeferredLightingPass",
        [&](DeferredLightingPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.albedo        = pass_builder.sample(gbuffer.albedo_occlusion);
            data.normal        = pass_builder.sample(gbuffer.normal_roughness_metallic);
            data.emissive      = pass_builder.sample(gbuffer.emissive);
            data.shading_model = pass_builder.sample(gbuffer.shading_model_clearcoat);
            data.depth         = pass_builder.sample(gbuffer.depth_stencil);
            if (shadow_map_h.valid()) {
                data.shadow_map = pass_builder.sample(shadow_map_h);
            }
            if (spot_shadow_h.valid()) {
                data.spot_shadow_maps = pass_builder.sample(spot_shadow_h);
            }
            if (point_shadow_h.valid()) {
                data.point_shadow_cubes = pass_builder.sample(point_shadow_h);
            }
            data.cluster_grid     = pass_builder.read(culling->cluster_grid_buffer);
            data.light_index_list = pass_builder.read(culling->light_index_list);

            if (has_existing_bg) {
                data.lit_output = pass_builder.render(existing_color);
            } else {
                auto hdr_desc   = GPUTextureDescriptor{};
                hdr_desc.label  = "deferred_hdr_color";
                hdr_desc.size   = {extent.width, extent.height, 1};
                hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
                hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.lit_output = pass_builder.render(pass_builder.create<FrameGraphTexture>(hdr_desc));
            }
            data.environment_map = ctx.scene.environment_map;
        },
        [this, extent, camera_uniforms, has_existing_bg, shadow_pass_ptr, spot_view_h, point_view_h, spot_slice_in, lights_slice_in, &scene = ctx.scene](const DeferredLightingPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid() || !lighting_pipeline.valid()) {
                return;
            }

            auto albedo_tex        = resources.get<FrameGraphTexture>(data.albedo);
            auto normal_tex        = resources.get<FrameGraphTexture>(data.normal);
            auto emissive_tex      = resources.get<FrameGraphTexture>(data.emissive);
            auto shading_model_tex = resources.get<FrameGraphTexture>(data.shading_model);
            auto depth_tex         = resources.get<FrameGraphTexture>(data.depth);
            auto lit_tex           = resources.get<FrameGraphTexture>(data.lit_output);
            auto cluster_grid_buf  = resources.get<FrameGraphBuffer>(data.cluster_grid);
            auto index_list_buf    = resources.get<FrameGraphBuffer>(data.light_index_list);

            if (!albedo_tex || !normal_tex || !emissive_tex || !shading_model_tex || !depth_tex || !lit_tex || !cluster_grid_buf || !index_list_buf) {
                return;
            }

            GPUTextureViewHandle s_view = default_shadow_view.handle;
            if (data.shadow_map.valid()) {
                if (auto shadow_tex = resources.get<FrameGraphTexture>(data.shadow_map)) {
                    s_view = shadow_tex->view;
                }
            }

            GPUTextureViewHandle spot_view = default_spot_shadow_view.handle;
            if (data.spot_shadow_maps.valid()) {
                if (shadow_pass_ptr && shadow_pass_ptr->get_spot_array_view().valid()) {
                    spot_view = shadow_pass_ptr->get_spot_array_view();
                } else if (spot_view_h.valid()) {
                    spot_view = spot_view_h;
                }
            }

            GPUTextureViewHandle point_view = default_point_shadow_view.handle;
            if (data.point_shadow_cubes.valid()) {
                if (shadow_pass_ptr && shadow_pass_ptr->get_point_cube_view().valid()) {
                    point_view = shadow_pass_ptr->get_point_cube_view();
                } else if (point_view_h.valid()) {
                    point_view = point_view_h;
                }
            }

            Array<GPUBindGroupEntry, 17> entries{};
            entries[0].type    = GPUResourceType::TEXTURE;
            entries[0].binding = 0;
            entries[0].texture = albedo_tex->view;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = normal_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = emissive_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = shading_model_tex->view;

            entries[4].type    = GPUResourceType::TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = depth_tex->view;

            auto u_slice = fg_ctx->create_uniform(camera_uniforms);

            entries[5].type    = GPUResourceType::BUFFER;
            entries[5].binding = 5;
            entries[5].buffer  = u_slice;

            entries[6].type    = GPUResourceType::TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = s_view;

            entries[7].type    = GPUResourceType::SAMPLER;
            entries[7].binding = 7;
            entries[7].sampler = shadow_sampler.handle;

            entries[8].type          = GPUResourceType::BUFFER;
            entries[8].binding       = 8;
            entries[8].buffer.buffer = cluster_grid_buf->buffer;
            entries[8].buffer.offset = 0;
            entries[8].buffer.size   = 0;

            entries[9].type          = GPUResourceType::BUFFER;
            entries[9].binding       = 9;
            entries[9].buffer.buffer = index_list_buf->buffer;
            entries[9].buffer.offset = 0;
            entries[9].buffer.size   = 0;

            auto lights_slice = lights_slice_in;
            if (!lights_slice.valid() && fg_ctx->scene_lighting && fg_ctx->scene_lighting->lights_slice.valid()) {
                lights_slice = fg_ctx->scene_lighting->lights_slice;
            }
            if (!lights_slice.valid() && fg_ctx->arena) {
                SceneLighting sl{};
                sl.init(scene, *fg_ctx->arena, fg_ctx->device);
                lights_slice = sl.lights_slice;
            }

            entries[10].type    = GPUResourceType::BUFFER;
            entries[10].binding = 10;
            entries[10].buffer  = lights_slice;

            GPUTextureViewHandle env_view = data.environment_map.valid() ? data.environment_map : default_env_view.handle;
            entries[11].type              = GPUResourceType::TEXTURE;
            entries[11].binding           = 11;
            entries[11].texture           = env_view;

            entries[12].type    = GPUResourceType::TEXTURE;
            entries[12].binding = 12;
            entries[12].texture = default_brdf_lut_view.handle;

            entries[13].type    = GPUResourceType::SAMPLER;
            entries[13].binding = 13;
            entries[13].sampler = environment_sampler.handle;

            entries[14].type    = GPUResourceType::TEXTURE;
            entries[14].binding = 14;
            entries[14].texture = spot_view;

            entries[15].type    = GPUResourceType::TEXTURE;
            entries[15].binding = 15;
            entries[15].texture = point_view;

            entries[16].type    = GPUResourceType::BUFFER;
            entries[16].binding = 16;
            GPUBufferSlice active_spot_slice = (shadow_pass_ptr && shadow_pass_ptr->get_spot_shadows_slice().valid())
                                                   ? shadow_pass_ptr->get_spot_shadows_slice()
                                                   : spot_slice_in;
            if (active_spot_slice.valid()) {
                entries[16].buffer = active_spot_slice;
            } else {
                entries[16].buffer.buffer = default_spot_shadows_buffer.handle;
                entries[16].buffer.offset = 0;
                entries[16].buffer.size   = sizeof(GPUSpotShadowData);
            }

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = blayouts.at(0);
            bg_desc.entries = entries;
            auto bg         = fg_ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = lit_tex->view;
            color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
            color_attachment.load_op     = has_existing_bg ? GPULoadOp::LOAD : GPULoadOp::CLEAR;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_attachment;

            auto cmd = fg_ctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);
            cmd.set_pipeline(lighting_pipeline);
            cmd.set_bind_group(0, bg);
            cmd.draw(6, 1, 0, 0);
            cmd.end_render_pass();
        });

    targets->color = lighting_data.lit_output;
    targets->depth = gbuffer.depth_stencil;

    uint        triangles  = 0;
    const usize draw_count = vis ? vis->mesh_indices.size() : ctx.scene.meshes.size();
    for (usize i = 0; i < draw_count; ++i) {
        const uint mesh_idx = vis ? vis->mesh_indices[i] : static_cast<uint>(i);
        if (mesh_idx < static_cast<uint>(ctx.scene.meshes.size())) {
            triangles += ctx.scene.meshes[mesh_idx].index_count / 3;
        }
    }

    draw_calls       = static_cast<uint>(draw_count);
    primitives_count = triangles;
}
