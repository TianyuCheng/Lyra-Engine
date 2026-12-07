#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/Passes/VolumetricCloudPass.h>

using namespace lyra;
using namespace lyra;

namespace
{
    struct alignas(16) VolumetricCloudUniform
    {
        Matrix4x4 proj;
        Matrix4x4 view;
        Matrix4x4 inv_proj;
        Matrix4x4 inv_view;
        Vector4   camera_pos_and_time;
        Vector4   sun_dir_and_intensity;
        Vector4   sun_color_and_powder;
        Vector4   cloud_altitudes;
        Vector4   cloud_density_and_shape;
        Vector4   cloud_detail_and_wind;
        Vector4   cloud_wind_dir_and_shear;
        Vector4   cloud_lighting_params;
        Vector4   ambient_sky_color;
        Vector4   ambient_ground_color_and_intensity;
        uint      max_steps;
        uint      enable_tonemap;
        float     horizon_fade_distance;
        float     aerial_perspective;
    };

    static_assert(sizeof(VolumetricCloudUniform) == 432, "VolumetricCloudUniform must be 432 bytes");

    struct alignas(16) CloudShadowUniform
    {
        Matrix4x4 inv_light_view_proj;
        Vector4   sun_dir_and_strength;
        Vector4   cloud_altitudes;
        Vector4   cloud_density_and_shape;
        Vector4   cloud_wind_and_time;
        Vector4   cloud_wind_params;
    };

    static_assert(sizeof(CloudShadowUniform) == 144, "CloudShadowUniform must be 144 bytes");
} // namespace

bool VolumetricCloudPass::init(
    GPUDevice        device,
    Compiler         compiler,
    GPUTextureFormat color_format,
    ShaderCache*     shader_cache)
{
    if (initialized) {
        if (cached_color_format == color_format) {
            return true;
        }
        destroy();
    }

    this->device              = device;
    this->cached_color_format = color_format;

    // 1. compile and reflect volumetric cloud pass shaders
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module         = "sys://Shaders/Sky/VolumetricCloudPass.slang";
    shader_desc.vertex_entry   = "vsmain";
    shader_desc.fragment_entry = "fsmain";

    // 2. linear clamp sampler
    auto sdesc           = GPUSamplerDescriptor{};
    sdesc.label          = "volumetric_cloud_linear_sampler";
    sdesc.min_filter     = GPUFilterMode::LINEAR;
    sdesc.mag_filter     = GPUFilterMode::LINEAR;
    sdesc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
    sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler       = device.create_sampler(sdesc);

    // 3. default 1x1 depth texture fallback
    default_depth_tex  = execute([&]() {
        auto dtex_desc            = GPUTextureDescriptor{};
        dtex_desc.label           = "volumetric_cloud_default_depth";
        dtex_desc.size            = {1, 1, 1};
        dtex_desc.dimension       = GPUTextureDimension::x2D;
        dtex_desc.format          = GPUTextureFormat::R32FLOAT;
        dtex_desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        dtex_desc.mip_level_count = 1;
        return device.create_texture(dtex_desc);
    });
    default_depth_view = default_depth_tex.create_view();

    execute([&]() {
        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "volumetric_cloud_init_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);
        cmdbuf.resource_barrier(state_transition(
            default_depth_tex,
            undefined_texture_state(),
            shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmdbuf.submit();
        device.wait();
    });

    // 4. render pipeline with hardware alpha blending
    Vector<GPUColorTargetState> rstates;
    auto                        color_state = GPUColorTargetState{};
    color_state.format                      = color_format;
    color_state.write_mask                  = GPUColorWrite::ALL;
    color_state.blend_enable                = true;
    color_state.blend.color.operation       = GPUBlendOperation::ADD;
    color_state.blend.color.src_factor      = GPUBlendFactor::SRC_ALPHA;
    color_state.blend.color.dst_factor      = GPUBlendFactor::ONE_MINUS_SRC_ALPHA;
    color_state.blend.alpha.operation       = GPUBlendOperation::ADD;
    color_state.blend.alpha.src_factor      = GPUBlendFactor::ONE;
    color_state.blend.alpha.dst_factor      = GPUBlendFactor::ONE_MINUS_SRC_ALPHA;
    rstates.push_back(color_state);

    pipeline = RenderPipelineBuilder(device, compiler)
                   .with_shader_cache(shader_cache)
                   .with_shader(shader_desc)
                   .with_cull_mode(GPUCullMode::NONE)
                   .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                   .with_front_face(GPUFrontFace::CCW)
                   .with_target(color_state)
                   .without_depth_stencil()
                   .with_label("volumetric_cloud_pipeline")
                   .build();
    if (!pipeline.valid()) {
        return false;
    }

    // 5. directional cloud shadow compute pipeline
    {
        PipelineShaderDescriptor shadow_desc{};
        shadow_desc.module        = "sys://Shaders/Sky/CloudShadowMap.slang";
        shadow_desc.compute_entry = "csmain";

        shadow_pipeline = ComputePipelineBuilder(device, compiler)
                              .with_shader_cache(shader_cache)
                              .with_shader(shadow_desc)
                              .with_label("cloud_shadow_map_pipeline")
                              .build();
    }

    initialized = pipeline.valid() && shadow_pipeline.valid();
    return initialized;
}

void VolumetricCloudPass::destroy()
{
    if (!initialized) {
        return;
    }

    device.wait();

    if (default_depth_view.valid()) default_depth_view.destroy();
    if (default_depth_tex.valid()) default_depth_tex.destroy();
    if (linear_sampler.valid()) linear_sampler.destroy();
    shadow_pipeline.destroy();
    pipeline.destroy();

    initialized = false;
}

VolumetricCloudPassData VolumetricCloudPass::add(FrameGraphBuilder& builder, const VolumetricCloudPassParams& params)
{
    return builder.add_pass<VolumetricCloudPassData>(
        "VolumetricCloudPass",
        [&](VolumetricCloudPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_output = pass_builder.render(params.color_target);
            if (params.depth_target.valid()) {
                (void)pass_builder.sample(params.depth_target);
            }
        },
        [this, params, extent = params.view.render_extent](
            const VolumetricCloudPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid() || pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            auto color_tex = resources.get<FrameGraphTexture>(data.color_output);
            if (!color_tex) {
                return;
            }

            // resolve directional sunlight from scene
            Vector3 sun_dir       = Vector3(0.0f, 1.0f, 0.0f);
            Vector3 sun_color     = params.sun_color;
            float   sun_intensity = params.sun_intensity;

            for (const auto& light : params.scene.directional_lights) {
                if (light.type == RenderLightType::DIRECTIONAL) {
                    sun_dir       = -glm::normalize(light.direction);
                    sun_color     = light.color;
                    sun_intensity = light.intensity > 1000.0f ? light.intensity / 1000.0f : light.intensity;
                    break;
                }
            }

            // resolve cloud uniform buffer
            VolumetricCloudUniform u{};
            u.proj                               = params.view.projection;
            u.view                               = params.view.view;
            u.inv_proj                           = params.view.inv_projection;
            u.inv_view                           = params.view.inv_view;
            u.camera_pos_and_time                = Vector4(params.view.camera_position, params.time);
            u.sun_dir_and_intensity              = Vector4(sun_dir, sun_intensity);
            u.sun_color_and_powder               = Vector4(sun_color, params.powder_scale);
            u.cloud_altitudes                    = Vector4(params.bottom_altitude, params.top_altitude, params.max_march_distance, params.planet_radius);
            u.cloud_density_and_shape            = Vector4(params.coverage, params.density_scale, params.cloud_type, params.shape_scale);
            u.cloud_detail_and_wind              = Vector4(params.detail_scale, params.detail_strength, params.curl_strength, params.wind_speed);
            u.cloud_wind_dir_and_shear           = Vector4(params.wind_direction, params.height_shear);
            u.cloud_lighting_params              = Vector4(params.phase_g_forward, params.phase_g_backward, params.phase_blend, params.multi_scatter_boost);
            u.ambient_sky_color                  = Vector4(params.ambient_sky_color, 0.0f);
            u.ambient_ground_color_and_intensity = Vector4(params.ambient_ground_color, params.ambient_intensity);
            u.max_steps                          = params.max_steps;
            u.enable_tonemap                     = params.enable_tonemap ? 1u : 0u;
            u.horizon_fade_distance              = params.horizon_fade_distance;
            u.aerial_perspective                 = params.aerial_perspective;

            auto u_slice = ctx->create_uniform(u);

            // resolve depth texture
            GPUTextureView depth_view = default_depth_view;
            if (params.depth_target.valid()) {
                auto depth_tex = resources.get<FrameGraphTexture>(params.depth_target);
                if (depth_tex && depth_tex->view.valid()) {
                    depth_view = depth_tex->view;
                }
            }

            Array<GPUBindGroupEntry, 3> entries{};
            entries.at(0).type    = GPUResourceType::BUFFER;
            entries.at(0).binding = 0;
            entries.at(0).buffer  = u_slice;

            entries.at(1).type    = GPUResourceType::TEXTURE;
            entries.at(1).binding = 1;
            entries.at(1).texture = depth_view;

            entries.at(2).type    = GPUResourceType::SAMPLER;
            entries.at(2).binding = 2;
            entries.at(2).sampler = linear_sampler;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_att        = GPURenderPassColorAttachment{};
            color_att.view        = color_tex->view;
            color_att.load_op     = params.color_load_op;
            color_att.store_op    = GPUStoreOp::STORE;
            color_att.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 0.0f};

            auto pass_desc              = GPURenderPassDescriptor{};
            pass_desc.color_attachments = color_att;

            auto command = ctx->cmdlist;
            command.begin_render_pass(pass_desc);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            command.set_scissor_rect(0, 0, extent.width, extent.height);
            command.set_pipeline(pipeline);
            if (bg.valid()) {
                command.set_bind_group(0, bg);
            }
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });
}

CloudShadowData VolumetricCloudPass::add_shadow_map(FrameGraphBuilder& builder, const VolumetricCloudPassParams& params)
{
    CloudShadowData result{};
    if (!initialized || !shadow_pipeline.valid() || !params.enable_cloud_shadows) {
        return result;
    }

    const uint  res      = std::clamp(params.shadow_resolution, 64u, 1024u);
    const float extent_m = std::max(500.0f, params.shadow_extent_km * 1000.0f);

    Vector3 sun_dir = Vector3(0.0f, 1.0f, 0.0f);
    for (const auto& light : params.scene.directional_lights) {
        if (light.type == RenderLightType::DIRECTIONAL) {
            sun_dir = -glm::normalize(light.direction);
            break;
        }
    }

    // Build orthographic light view-projection centered on camera XZ, snapped to texel size
    const float   texel_size = (2.0f * extent_m) / static_cast<float>(res);
    const Vector3 center(
        std::floor(params.view.camera_position.x / texel_size) * texel_size,
        0.0f,
        std::floor(params.view.camera_position.z / texel_size) * texel_size);

    const Vector3   safe_dir   = glm::normalize(Vector3(sun_dir.x, std::max(0.05f, sun_dir.y), sun_dir.z));
    const Vector3   up         = std::abs(safe_dir.y) > 0.99f ? Vector3(0.0f, 0.0f, 1.0f) : Vector3(0.0f, 1.0f, 0.0f);
    const Matrix4x4 light_view = glm::lookAt(center + safe_dir * 5000.0f, center, up);
    const Matrix4x4 light_proj = glm::ortho(-extent_m, extent_m, -extent_m, extent_m, 100.0f, 10000.0f);
    const Matrix4x4 light_vp   = light_proj * light_view;
    const Matrix4x4 inv_vp     = glm::inverse(light_vp);

    return builder.add_pass<CloudShadowData>(
        "CloudShadowMapPass",
        [&, res, light_vp](CloudShadowData& data, FrameGraphPassBuilder& pb) {
            GPUTextureDescriptor tdesc{};
            tdesc.label           = "cloud_shadow_map";
            tdesc.size            = {res, res, 1};
            tdesc.dimension       = GPUTextureDimension::x2D;
            tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            tdesc.mip_level_count = 1;

            data.shadow_map      = pb.create<FrameGraphTexture>(tdesc);
            data.shadow_map      = pb.write(data.shadow_map);
            data.light_view_proj = light_vp;
            data.shadow_strength = params.shadow_strength;
        },
        [this, params, res, sun_dir, inv_vp](const CloudShadowData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !shadow_pipeline.valid()) {
                return;
            }
            auto shadow_tex = resources.get<FrameGraphTexture>(data.shadow_map);
            if (!shadow_tex) {
                return;
            }

            CloudShadowUniform u{};
            u.inv_light_view_proj     = inv_vp;
            u.sun_dir_and_strength    = Vector4(sun_dir, params.shadow_strength);
            u.cloud_altitudes         = Vector4(params.bottom_altitude, params.top_altitude, params.planet_radius, static_cast<float>(res));
            u.cloud_density_and_shape = Vector4(params.coverage, params.density_scale, params.cloud_type, params.shape_scale);
            u.cloud_wind_and_time     = Vector4(params.wind_direction, params.time);
            u.cloud_wind_params       = Vector4(params.wind_speed, params.height_shear, params.curl_strength, 0.0f);
            auto u_slice              = ctx->create_uniform(u);

            Array<GPUBindGroupEntry, 2> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = shadow_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "cloud_shadow_map_bg";
            bg_desc.layout  = shadow_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(shadow_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((res + 7u) / 8u, (res + 7u) / 8u, 1u);
        });
}
