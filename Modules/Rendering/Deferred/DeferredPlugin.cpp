#include <Lyra/Compiler.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>

#include "DeferredSettings.h"

using namespace lyra;

/**
 * @brief Camera and lighting environment uniforms matching `CameraUniforms` in `sys://Shaders/Deferred/DeferredLighting.slang`.
 */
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

struct DeferredRendererInstance
{
    RendererDescriptor descriptor;
    DeferredSettings   settings;
    RendererStats      stats;

    GPUDevice device;
    Compiler  compiler;

    // composed passes
    GBufferPass                 gbuffer_pass;
    ShadowMapPass               shadow_pass;
    SkyPass                     skybox_pass;
    MotionVectorPass            motion_vector_pass;
    TAAPass                     taa_pass;
    TonemappingPass             tonemap_pass;
    LightCullingPass            light_culling_pass;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;

    // lighting resolve pipeline handles
    GPUShaderModule                  vshader;
    GPUShaderModule                  fshader;
    GPUPipelineLayout                lighting_playout;
    GPURenderPipeline                lighting_pipeline;
    Vector<GPUBindGroupLayoutHandle> blayouts;

    GPUSampler     shadow_sampler;
    GPUTexture     default_shadow_map;
    GPUTextureView default_shadow_view;
    GPUTexture     default_spot_shadow_map;
    GPUTextureView default_spot_shadow_view;
    GPUTexture     default_point_shadow_map;
    GPUTextureView default_point_shadow_view;
    GPUBuffer      default_spot_shadows_buffer;
    GPUSampler     environment_sampler;
    GPUTexture     default_env_map;
    GPUTextureView default_env_view;
    GPUTexture     default_brdf_lut;
    GPUTextureView default_brdf_lut_view;

    GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
    GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;

    bool initialized = false;

    bool init(
        GPUDevice        in_device,
        Compiler         in_compiler,
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT)
    {
        if (initialized) {
            if (cached_color_format == color_format && cached_depth_format == depth_format) {
                return true;
            }
            shutdown();
        }

        device              = in_device;
        compiler            = in_compiler;
        cached_color_format = color_format;
        cached_depth_format = depth_format;

        if (!RHI::api() || !compiler.handle.valid()) {
            return false;
        }

        // 1. Initialize G-Buffer pass
        if (!gbuffer_pass.init(device, compiler, depth_format)) {
            return false;
        }

        // 2. Initialize shadow map pass
        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
        shadow_pass.init(device, compiler, cached_depth_format, "sys://Shaders", geometry_bind_group_cache);

        // 3. Initialize skybox pass (linear HDR), motion vectors, TAA, and tonemapping pass
        skybox_pass.init(device, compiler, GPUTextureFormat::RGBA16FLOAT, cached_depth_format);
        motion_vector_pass.init(device, compiler, cached_depth_format, descriptor.shader_cache, descriptor.file_loader);
        taa_pass.init(device, compiler, descriptor.shader_cache, descriptor.file_loader);
        tonemap_pass.init(device, compiler, cached_color_format);

        // 4. Initialize clustered light culling pass
        light_culling_pass.init(device, compiler);

        // 5. Compile DeferredLighting shader
        auto module = execute([&]() {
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

        vshader = execute([&]() {
            auto code = (*module)->get_shader_blob("vsmain");
            if (!code) return GPUShaderModule{};
            auto desc  = GPUShaderModuleDescriptor{};
            desc.label = "deferred_lighting_vs";
            desc.data  = code->data;
            desc.size  = code->size;
            return device.create_shader_module(desc);
        });

        fshader = execute([&]() {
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

        lighting_playout = execute([&]() {
            auto pdesc               = GPUPipelineLayoutDescriptor{};
            pdesc.bind_group_layouts = blayouts;
            pdesc.immediate_size     = (*reflection)->get_immediate_size().value_or(0);
            return device.create_pipeline_layout(pdesc);
        });

        lighting_pipeline = execute([&]() {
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

        shadow_sampler = execute([&]() {
            auto sdesc           = GPUSamplerDescriptor{};
            sdesc.label          = "deferred_shadow_sampler";
            sdesc.min_filter     = GPUFilterMode::NEAREST;
            sdesc.mag_filter     = GPUFilterMode::NEAREST;
            sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
            sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
            return device.create_sampler(sdesc);
        });

        default_shadow_map  = execute([&]() {
            auto sdesc   = GPUTextureDescriptor{};
            sdesc.label  = "deferred_default_shadow_map";
            sdesc.size   = {1, 1, 1};
            sdesc.format = GPUTextureFormat::DEPTH32FLOAT;
            sdesc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            return device.create_texture(sdesc);
        });
        default_shadow_view = default_shadow_map.create_view();

        default_spot_shadow_map = execute([&]() {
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

        default_point_shadow_map = execute([&]() {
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

        default_spot_shadows_buffer = execute([&]() {
            auto bdesc  = GPUBufferDescriptor{};
            bdesc.label = "deferred_default_spot_shadows_buffer";
            bdesc.size  = sizeof(GPUSpotShadowData);
            bdesc.usage = GPUBufferUsage::STORAGE;
            return device.create_buffer(bdesc);
        });

        environment_sampler = execute([&]() {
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

        default_env_map = execute([&]() {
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

        default_brdf_lut      = execute([&]() {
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

        execute([&]() {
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

        initialized = gbuffer_pass.valid() && lighting_pipeline.valid();
        return initialized;
    }

    void shutdown()
    {
        if (!initialized) {
            return;
        }

        device.wait();

        gbuffer_pass.destroy();
        shadow_pass.destroy();
        skybox_pass.destroy();
        motion_vector_pass.destroy();
        taa_pass.destroy();
        tonemap_pass.destroy();
        light_culling_pass.destroy();
        if (geometry_bind_group_cache) {
            geometry_bind_group_cache->destroy();
            geometry_bind_group_cache.reset();
        }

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

        initialized = false;
    }
};

CString get_name()
{
    return "Deferred Renderer";
}

RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererFeature::RASTERIZATION |
                                  RendererFeature::HARDWARE_RAYTRACING |
                                  RendererFeature::POST_PROCESSING |
                                  RendererFeature::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH |
                                  PrimitiveSupport::BVH;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    return caps;
}

bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto instance        = std::make_unique<DeferredRendererInstance>();
    instance->descriptor = descriptor;
    instance->device     = descriptor.device;
    instance->compiler   = descriptor.compiler;

    if (RHI::api() && descriptor.compiler.handle.valid()) {
        if (!instance->init(descriptor.device, descriptor.compiler, descriptor.color_format, descriptor.depth_format)) {
            return false;
        }
    }

    out_handle = RendererHandle(instance.release());
    return true;
}

void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->shutdown();
        delete ptr;
    }
}

void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->descriptor.initial_extent = {width, height};
        ptr->taa_pass.reset_history();
    }
}

bool configure(RendererHandle handle, const TOML& config)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->settings.from_toml(config);
        return true;
    }
    return false;
}

TOML serialize(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        return ptr->settings.to_toml();
    }
    return {};
}

void inspect(RendererHandle handle)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        ptr->settings.draw_inspector();
        ui::section("Telemetry", LYRA_ICON_INFO, [&]() {
            ui::properties([&]() {
                ui::integer("Draw Calls", (int&)ptr->stats.draw_calls);
                ui::integer("Primitives Rendered", (int&)ptr->stats.primitives_count);
            });
        });
    }
}

void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto ptr = handle.as_type<DeferredRendererInstance>()) {
        out_stats = ptr->stats;
    }
}

FrameGraph::TextureHandle render(
    RendererHandle            handle,
    const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<DeferredRendererInstance>();
    if (!renderer) {
        return ctx.color_target;
    }

    if (!ctx.color_target.valid()) {
        return ctx.color_target;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (extent.width == 0 || extent.height == 0) {
        return ctx.color_target;
    }

    // lazy-init if created without active RHI or if formats changed
    if (!renderer->initialized && RHI::api()) {
        auto dev  = RHI::get_current_device();
        auto comp = renderer->compiler.handle.valid() ? renderer->compiler : (ctx.services ? *ctx.services->try_get<Compiler*>() : Compiler{});
        if (comp.handle.valid()) {
            renderer->init(dev, comp, ctx.color_format, ctx.depth_format);
        }
    }

    if (!renderer->initialized) {
        return ctx.color_target;
    }

    RenderView view    = ctx.view;
    view.render_extent = extent;

    // 0. Shadow mapping pass (if shadows enabled and any directional/spot/point light casts shadows)
    FrameGraphHandle<FrameGraphTexture> shadow_map_h{};
    FrameGraphHandle<FrameGraphTexture> spot_shadow_h{};
    FrameGraphHandle<FrameGraphTexture> point_shadow_h{};
    bool                                has_local_shadows = false;
    for (const auto& ll : ctx.scene.local_lights) {
        if (ll.cast_shadows && ll.range > 0.0f) {
            has_local_shadows = true;
            break;
        }
    }
    if (renderer->settings.enable_shadows && (!ctx.scene.directional_lights.empty() || has_local_shadows) && renderer->shadow_pass.valid()) {
        auto s_data    = renderer->shadow_pass.add(ctx.builder, view, ctx.scene);
        shadow_map_h   = s_data.shadow_map_array;
        spot_shadow_h  = s_data.spot_shadow_maps;
        point_shadow_h = s_data.point_shadow_cubes;
    }

    // 1. G-Buffer pass
    auto gbuffer = renderer->gbuffer_pass.add(ctx.builder, view, ctx.scene, extent);

    // 2. Clustered light culling pass
    auto culling = renderer->light_culling_pass.add(ctx.builder, view, ctx.scene, ctx.scene_lighting ? ctx.scene_lighting->lights_slice : GPUBufferSlice{});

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
    camera_uniforms.light_view_proj   = renderer->shadow_pass.get_light_view_proj();

    float near_p                   = (view.near_plane > 0.0f) ? view.near_plane : 0.1f;
    float far_p                    = (view.far_plane > near_p) ? view.far_plane : 100.0f;
    camera_uniforms.cluster_params = Vector4(
        static_cast<float>(extent.width),
        static_cast<float>(extent.height),
        near_p,
        far_p);
    camera_uniforms.cluster_dims = Vector4(
        static_cast<float>(culling.cluster_grid_x),
        static_cast<float>(culling.cluster_grid_y),
        static_cast<float>(culling.cluster_grid_z),
        static_cast<float>(ctx.scene.directional_lights.size() + ctx.scene.local_lights.size()));
    for (size_t i = 0; i < 9; ++i) {
        camera_uniforms.env_sh[i] = ctx.scene.env_sh[i];
    }

    // 3. Deferred lighting composition pass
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
            data.cluster_grid     = pass_builder.read(culling.cluster_grid_buffer);
            data.light_index_list = pass_builder.read(culling.light_index_list);

            auto hdr_desc        = GPUTextureDescriptor{};
            hdr_desc.label       = "deferred_hdr_color";
            hdr_desc.size        = {extent.width, extent.height, 1};
            hdr_desc.format      = GPUTextureFormat::RGBA16FLOAT;
            hdr_desc.usage       = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.lit_output      = pass_builder.render(pass_builder.create<FrameGraphTexture>(hdr_desc));
            data.environment_map = ctx.scene.environment_map;
        },
        [renderer, extent, camera_uniforms, &scene = ctx.scene](const DeferredLightingPassData& data, FrameGraphResources& resources, FrameGraphContext* fg_ctx) {
            if (!fg_ctx || !fg_ctx->cmdlist.handle.valid() || !renderer->lighting_pipeline.valid()) {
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

            GPUTextureViewHandle s_view = renderer->default_shadow_view.handle;
            if (data.shadow_map.valid()) {
                if (auto shadow_tex = resources.get<FrameGraphTexture>(data.shadow_map)) {
                    s_view = shadow_tex->view;
                }
            }

            GPUTextureViewHandle spot_view = renderer->default_spot_shadow_view.handle;
            if (data.spot_shadow_maps.valid() && renderer->shadow_pass.get_spot_array_view().valid()) {
                spot_view = renderer->shadow_pass.get_spot_array_view();
            }

            GPUTextureViewHandle point_view = renderer->default_point_shadow_view.handle;
            if (data.point_shadow_cubes.valid() && renderer->shadow_pass.get_point_cube_view().valid()) {
                point_view = renderer->shadow_pass.get_point_cube_view();
            }

            GPUBufferSlice spot_slice = renderer->shadow_pass.get_spot_shadows_slice();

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
            entries[7].sampler = renderer->shadow_sampler.handle;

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

            auto lights_slice = renderer->light_culling_pass.get_lights_slice();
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

            GPUTextureViewHandle env_view = renderer->default_env_view.handle;
            if (data.environment_map.valid()) {
                env_view = data.environment_map;
            }

            entries[11].type    = GPUResourceType::TEXTURE;
            entries[11].binding = 11;
            entries[11].texture = env_view;

            entries[12].type    = GPUResourceType::TEXTURE;
            entries[12].binding = 12;
            entries[12].texture = renderer->default_brdf_lut_view.handle;

            entries[13].type    = GPUResourceType::SAMPLER;
            entries[13].binding = 13;
            entries[13].sampler = renderer->environment_sampler.handle;

            entries[14].type    = GPUResourceType::TEXTURE;
            entries[14].binding = 14;
            entries[14].texture = spot_view;

            entries[15].type    = GPUResourceType::TEXTURE;
            entries[15].binding = 15;
            entries[15].texture = point_view;

            entries[16].type    = GPUResourceType::BUFFER;
            entries[16].binding = 16;
            if (spot_slice.valid()) {
                entries[16].buffer = spot_slice;
            } else {
                entries[16].buffer.buffer = renderer->default_spot_shadows_buffer.handle;
                entries[16].buffer.offset = 0;
                entries[16].buffer.size   = sizeof(GPUSpotShadowData);
            }

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = renderer->blayouts.at(0);
            bg_desc.entries = entries;
            auto bg         = fg_ctx->allocate(bg_desc);

            auto color_attachment = GPURenderPassColorAttachment{};
            color_attachment.view = lit_tex->view;
            if (renderer->settings.background.mode == BackgroundMode::SOLID_COLOR) {
                const auto& cc               = renderer->settings.background.clear_color;
                color_attachment.clear_value = GPUColor{cc.x, cc.y, cc.z, cc.w};
            } else {
                color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
            }
            color_attachment.load_op  = GPULoadOp::CLEAR;
            color_attachment.store_op = GPUStoreOp::STORE;

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_attachment;

            auto cmd = fg_ctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);
            cmd.set_pipeline(renderer->lighting_pipeline);
            cmd.set_bind_group(0, bg);
            cmd.draw(6, 1, 0, 0);
            cmd.end_render_pass();
        });

    auto hdr_color = lighting_data.lit_output;
    if (renderer->settings.background.mode != BackgroundMode::SOLID_COLOR && renderer->skybox_pass.valid()) {
        SkyPassParams sky_params{};
        sky_params.color_target  = lighting_data.lit_output;
        sky_params.depth_target  = gbuffer.depth_stencil;
        sky_params.mode          = (renderer->settings.background.mode == BackgroundMode::CUBEMAP) ? SkyMode::CUBEMAP : SkyMode::ATMOSPHERE;
        sky_params.exposure      = renderer->settings.background.sky_exposure;
        sky_params.rotation      = renderer->settings.background.sky_rotation;
        sky_params.depth_load_op = GPULoadOp::LOAD;
        sky_params.color_load_op = GPULoadOp::LOAD;

        auto sky_data = renderer->skybox_pass.add(ctx.builder, view, ctx.scene, sky_params);
        hdr_color     = sky_data.color_output;
    }

    if (renderer->settings.enable_taa && renderer->motion_vector_pass.valid() && renderer->taa_pass.valid() && gbuffer.depth_stencil.valid()) {
        auto mv_data  = renderer->motion_vector_pass.add(ctx.builder, view, ctx.scene, gbuffer.depth_stencil, extent);
        auto taa_data = renderer->taa_pass.add(ctx.builder, hdr_color, gbuffer.depth_stencil, mv_data.motion_vectors, extent, renderer->settings.taa);
        hdr_color     = taa_data.color_output;
    }

    auto final_color = hdr_color;
    if (renderer->tonemap_pass.valid()) {
        auto tm_data = renderer->tonemap_pass.add(
            ctx.builder,
            hdr_color,
            extent,
            {},
            {},
            renderer->settings.tonemapping,
            ctx.color_format,
            ctx.color_target);
        final_color = tm_data.ldr_output;
    }

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer->stats.draw_calls       = static_cast<uint>(ctx.scene.meshes.size());
    renderer->stats.primitives_count = triangles;

    if (ctx.outputs) {
        ctx.outputs->depth = gbuffer.depth_stencil;
    }

    return final_color;
}

LYRA_EXPORT void prepare()
{
}

LYRA_EXPORT void cleanup()
{
}

LYRA_EXPORT RendererAPI create()
{
    RendererAPI api{};
    api.get_name         = get_name;
    api.get_capabilities = get_capabilities;
    api.create_renderer  = create_renderer;
    api.delete_renderer  = delete_renderer;
    api.resize           = resize;
    api.configure        = configure;
    api.serialize        = serialize;
    api.inspect          = inspect;
    api.get_statistics   = get_statistics;
    api.render           = render;
    return api;
}
