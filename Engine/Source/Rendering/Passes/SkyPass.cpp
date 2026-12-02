#include <Lyra/Utilities/Macros.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/Passes/SkyPass.h>

using namespace lyra;
using namespace lyra::passes;

namespace
{
    struct AtmosphereSkyUniform
    {
        Matrix4x4 proj;
        Matrix4x4 view;
        Matrix4x4 inv_proj;
        Matrix4x4 inv_view;
        Vector4   camera_pos_and_sun_intensity;
        Vector4   sun_dir_and_angular_radius;
        Vector4   sun_color_and_exposure_scale;
        Vector4   sky_params;
        Vector4   ground_albedo = Vector4(0.12f, 0.12f, 0.14f, 1.0f);
    };

    struct CubemapSkyboxUniform
    {
        Matrix4x4 inv_proj;
        Matrix4x4 inv_view;
        Vector4   camera_pos_and_exposure;
        Vector4   rotation_and_pad;
    };

    AtmosphereSkyUniform make_atmosphere_uniform(const RenderView& view, const RenderScene& scene)
    {
        AtmosphereSkyUniform u{};
        float                exposure_scale     = (view.exposure_scale > 0.0f) ? view.exposure_scale : (1.0f / (1.2f * 8192.0f));
        Vector3              sun_dir            = Vector3(0.2f, -0.6f, -0.7f);
        Vector3              sun_color          = Vector3(1.0f, 0.98f, 0.94f);
        float                sun_intensity      = 60000.0f;
        float                sun_angular_radius = 0.004675f;
        float                halo_size          = 12.0f;
        float                halo_falloff       = 80.0f;
        float                limb_darkening     = 0.6f;

        if (!scene.directional_lights.empty()) {
            const auto& light = scene.directional_lights[0];
            if (glm::length2(light.direction) > 1e-4f) {
                sun_dir = -glm::normalize(light.direction);
            }
            sun_color          = light.color;
            sun_intensity      = light.intensity;
            sun_angular_radius = light.angular_radius;
            halo_size          = light.halo_size;
            halo_falloff       = light.halo_falloff;
            limb_darkening     = light.limb_darkening;
        }

        u.proj                         = view.projection;
        u.view                         = view.view;
        u.inv_proj                     = view.inv_projection;
        u.inv_view                     = view.inv_view;
        u.camera_pos_and_sun_intensity = Vector4(view.camera_position, sun_intensity);
        u.sun_dir_and_angular_radius   = Vector4(sun_dir, sun_angular_radius);
        u.sun_color_and_exposure_scale = Vector4(sun_color, exposure_scale);
        u.sky_params                   = Vector4(halo_size, halo_falloff, limb_darkening, 0.8f);
        u.ground_albedo                = Vector4(0.12f, 0.12f, 0.14f, 1.0f);
        return u;
    }

    CubemapSkyboxUniform make_cubemap_uniform(const RenderView& view, float exposure, float rotation)
    {
        CubemapSkyboxUniform u{};
        u.inv_proj                = view.inv_projection;
        u.inv_view                = view.inv_view;
        u.camera_pos_and_exposure = Vector4(view.camera_position, exposure);
        u.rotation_and_pad        = Vector4(rotation, 0.0f, 0.0f, 0.0f);
        return u;
    }
} // namespace

bool SkyPass::init(
    GPUDevice        device,
    Compiler         compiler,
    GPUTextureFormat color_format,
    GPUTextureFormat depth_format)
{
    if (initialized) {
        if (cached_color_format == color_format && cached_depth_format == depth_format) {
            return true;
        }
        destroy();
    }

    this->device              = device;
    this->cached_color_format = color_format;
    this->cached_depth_format = depth_format;

    auto make_bundle = [&](CString module_path, CString label,
                           GPUTextureFormat color_fmt,
                           bool             depth_test = false) -> RenderPipelineBundle {
        PipelineShaderDescriptor shader_desc{};
        shader_desc.module         = module_path;
        shader_desc.vertex_entry   = "vsmain";
        shader_desc.fragment_entry = "fsmain";

        auto builder = RenderPipelineBuilder(device, compiler)
                           .with_shader(shader_desc)
                           .with_cull_mode(GPUCullMode::NONE)
                           .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                           .with_front_face(GPUFrontFace::CCW)
                           .with_target(color_fmt)
                           .with_label(label);

        if (depth_test) {
            builder.with_depth_stencil(cached_depth_format, false, GPUCompareFunction::LESS_EQUAL);
        } else {
            builder.without_depth_stencil();
        }

        return builder.build();
    };

    auto create_lut_texture = [&](uint width, uint height, GPUTextureFormat format, CString label) -> GPUTexture {
        auto desc            = GPUTextureDescriptor{};
        desc.label           = label;
        desc.size            = {width, height, 1};
        desc.format          = format;
        desc.usage           = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
        desc.dimension       = GPUTextureDimension::x2D;
        desc.mip_level_count = 1;
        desc.sample_count    = 1;
        return device.create_texture(desc);
    };

    // 1. build 3-LUT pipelines
    transmittance_pipeline = make_bundle(
        "sys://Shaders/Sky/AtmosphereTransmittanceLUT.slang",
        "atmo_transmittance_pipeline",
        GPUTextureFormat::RGBA16FLOAT);

    multiscatter_pipeline = make_bundle(
        "sys://Shaders/Sky/AtmosphereMultiScatterLUT.slang",
        "atmo_multiscatter_pipeline",
        GPUTextureFormat::RGBA16FLOAT);

    sky_view_pipeline = make_bundle(
        "sys://Shaders/Sky/AtmosphereSkyViewLUT.slang",
        "atmo_sky_view_pipeline",
        GPUTextureFormat::RGBA16FLOAT);

    // 2. build screen sky pipelines (procedural atmosphere & cubemap skybox)
    atmosphere_pipeline = make_bundle(
        "sys://Shaders/Sky/AtmosphereSkyPass.slang",
        "atmosphere_sky_render_pipeline",
        cached_color_format,
        true);

    cubemap_pipeline = make_bundle(
        "sys://Shaders/Sky/CubemapSkyboxPass.slang",
        "cubemap_skybox_render_pipeline",
        cached_color_format,
        true);

    if (!transmittance_pipeline.valid() || !multiscatter_pipeline.valid() ||
        !sky_view_pipeline.valid() || !atmosphere_pipeline.valid() || !cubemap_pipeline.valid()) {
        return false;
    }

    // 3. create static textures and views
    transmittance_lut_tex  = create_lut_texture(256, 64, GPUTextureFormat::RGBA16FLOAT, "transmittance_lut");
    transmittance_lut_view = transmittance_lut_tex.create_view();

    multiscatter_lut_tex  = create_lut_texture(32, 32, GPUTextureFormat::RGBA16FLOAT, "multiscatter_lut");
    multiscatter_lut_view = multiscatter_lut_tex.create_view();

    // 4. create linear clamp sampler
    auto s_desc           = GPUSamplerDescriptor{};
    s_desc.label          = "sky_linear_sampler";
    s_desc.min_filter     = GPUFilterMode::LINEAR;
    s_desc.mag_filter     = GPUFilterMode::LINEAR;
    s_desc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
    s_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    s_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler        = device.create_sampler(s_desc);

    // 5. bind group heap
    auto h_desc      = GPUBindGroupHeapDescriptor{};
    h_desc.page_size = 4096;
    heap             = device.create_bind_group_heap(h_desc);

    // 6. create static bind groups
    if (!multiscatter_pipeline.layout.bind_group_layouts.empty()) {
        Array<GPUBindGroupEntry, 2> entries{};
        entries.at(0).type    = GPUResourceType::TEXTURE;
        entries.at(0).binding = 0;
        entries.at(0).texture = transmittance_lut_view;

        entries.at(1).type    = GPUResourceType::SAMPLER;
        entries.at(1).binding = 1;
        entries.at(1).sampler = linear_sampler;

        auto bg_desc            = GPUBindGroupDescriptor{};
        bg_desc.heap            = heap;
        bg_desc.layout          = multiscatter_pipeline.layout.get_bind_group_layout(0);
        bg_desc.entries         = entries;
        multiscatter_bind_group = device.create_bind_group(bg_desc);
    }

    // 7. precompute static Transmittance LUT and Multi-Scattering LUT
    precompute_static_luts();

    initialized = true;
    return true;
}

void SkyPass::precompute_static_luts()
{
    auto cmd_desc  = GPUCommandBufferDescriptor{};
    cmd_desc.label = "atmosphere_precompute_luts";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);

    // 1. Transmittance LUT (256 x 64)
    cmdbuf.resource_barrier(state_transition(
        transmittance_lut_tex,
        undefined_texture_state(),
        color_attachment_texture_state()));

    {
        auto color_att        = GPURenderPassColorAttachment{};
        color_att.view        = transmittance_lut_view;
        color_att.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
        color_att.load_op     = GPULoadOp::CLEAR;
        color_att.store_op    = GPUStoreOp::STORE;

        auto desc              = GPURenderPassDescriptor{};
        desc.color_attachments = color_att;

        cmdbuf.begin_render_pass(desc);
        cmdbuf.set_viewport(0.0f, 0.0f, 256.0f, 64.0f);
        cmdbuf.set_scissor_rect(0, 0, 256, 64);
        cmdbuf.set_pipeline(transmittance_pipeline);
        cmdbuf.draw(6, 1, 0, 0);
        cmdbuf.end_render_pass();
    }

    // barrier between transmittance LUT and multi-scattering LUT
    cmdbuf.resource_barrier(state_transition(
        transmittance_lut_tex,
        color_attachment_texture_state(),
        shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));

    // 2. Multi-Scattering LUT (32 x 32)
    cmdbuf.resource_barrier(state_transition(
        multiscatter_lut_tex,
        undefined_texture_state(),
        color_attachment_texture_state()));
    {
        auto color_att        = GPURenderPassColorAttachment{};
        color_att.view        = multiscatter_lut_view;
        color_att.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
        color_att.load_op     = GPULoadOp::CLEAR;
        color_att.store_op    = GPUStoreOp::STORE;

        auto desc              = GPURenderPassDescriptor{};
        desc.color_attachments = color_att;

        cmdbuf.begin_render_pass(desc);
        cmdbuf.set_viewport(0.0f, 0.0f, 32.0f, 32.0f);
        cmdbuf.set_scissor_rect(0, 0, 32, 32);
        cmdbuf.set_pipeline(multiscatter_pipeline);
        if (multiscatter_bind_group.valid()) {
            cmdbuf.set_bind_group(0, multiscatter_bind_group);
        }
        cmdbuf.draw(6, 1, 0, 0);
        cmdbuf.end_render_pass();
    }

    cmdbuf.resource_barrier(state_transition(
        multiscatter_lut_tex,
        color_attachment_texture_state(),
        shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));

    cmdbuf.submit();
    device.wait();
}

void SkyPass::destroy()
{
    if (!initialized) {
        return;
    }

    device.wait();

    if (heap.valid()) heap.destroy();
    if (linear_sampler.valid()) linear_sampler.destroy();

    multiscatter_bind_group = {};

    if (multiscatter_lut_view.valid()) multiscatter_lut_view.destroy();
    if (multiscatter_lut_tex.valid()) multiscatter_lut_tex.destroy();
    multiscatter_lut_tex  = {};
    multiscatter_lut_view = {};

    if (transmittance_lut_view.valid()) transmittance_lut_view.destroy();
    if (transmittance_lut_tex.valid()) transmittance_lut_tex.destroy();
    transmittance_lut_tex  = {};
    transmittance_lut_view = {};

    atmosphere_pipeline.destroy();
    cubemap_pipeline.destroy();
    transmittance_pipeline.destroy();
    multiscatter_pipeline.destroy();
    sky_view_pipeline.destroy();

    initialized = false;
}

SkyData SkyPass::add(
    FrameGraphBuilder&   builder,
    const RenderView&    view,
    const RenderScene&   scene,
    const SkyPassParams& params)
{
    const GPUTextureViewHandle active_cubemap = params.cubemap.valid() ? params.cubemap : scene.environment_map;

    if (params.mode == SkyMode::CUBEMAP && active_cubemap.valid() && cubemap_pipeline.valid()) {
        return add_cubemap(builder, view, scene, params, active_cubemap);
    }

    return add_atmosphere(builder, view, scene, params);
}

SkyData SkyPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> color_target,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    const RenderView&                   view,
    const RenderScene&                  scene,
    GPULoadOp                           depth_load_op,
    GPULoadOp                           color_load_op,
    SkyMode                             mode,
    GPUTextureViewHandle                cubemap,
    float                               exposure,
    float                               rotation)
{
    SkyPassParams params{};
    params.color_target  = color_target;
    params.depth_target  = depth_target;
    params.mode          = mode;
    params.cubemap       = cubemap;
    params.exposure      = exposure;
    params.rotation      = rotation;
    params.depth_load_op = depth_load_op;
    params.color_load_op = color_load_op;
    return add(builder, view, scene, params);
}

SkyData SkyPass::add_atmosphere(
    FrameGraphBuilder&   builder,
    const RenderView&    view,
    const RenderScene&   scene,
    const SkyPassParams& params)
{
    auto sky_uniform = make_atmosphere_uniform(view, scene);

    // 1. Dynamic Sky-View LUT pass (192 x 108)
    struct SkyViewData
    {
        FrameGraphHandle<FrameGraphTexture> lut_target;
    };

    auto sky_view_data = builder.add_pass<SkyViewData>(
        "SkyViewLUTPass",
        [&](SkyViewData& data, FrameGraphPassBuilder& pass_builder) {
            auto lut_desc        = GPUTextureDescriptor{};
            lut_desc.label       = "sky_view_lut";
            lut_desc.size.width  = 192;
            lut_desc.size.height = 108;
            lut_desc.size.depth  = 1;
            lut_desc.dimension   = GPUTextureDimension::x2D;
            lut_desc.format      = GPUTextureFormat::RGBA16FLOAT;
            lut_desc.usage       = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.lut_target      = pass_builder.create<FrameGraphTexture>(lut_desc);
            data.lut_target      = pass_builder.render(data.lut_target);
        },
        [this, sky_uniform](const SkyViewData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !sky_view_pipeline.valid() || sky_view_pipeline.layout.bind_group_layouts.empty()) {
                return;
            }
            auto lut_tex = resources.get<FrameGraphTexture>(data.lut_target);
            if (!lut_tex) return;

            auto u_slice = ctx->create_uniform(sky_uniform);

            Array<GPUBindGroupEntry, 4> entries{};
            entries.at(0).type    = GPUResourceType::BUFFER;
            entries.at(0).binding = 0;
            entries.at(0).buffer  = u_slice;

            entries.at(1).type    = GPUResourceType::TEXTURE;
            entries.at(1).binding = 1;
            entries.at(1).texture = transmittance_lut_view;

            entries.at(2).type    = GPUResourceType::TEXTURE;
            entries.at(2).binding = 2;
            entries.at(2).texture = multiscatter_lut_view;

            entries.at(3).type    = GPUResourceType::SAMPLER;
            entries.at(3).binding = 3;
            entries.at(3).sampler = linear_sampler;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = sky_view_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_att        = GPURenderPassColorAttachment{};
            color_att.view        = lut_tex->view;
            color_att.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
            color_att.load_op     = GPULoadOp::CLEAR;
            color_att.store_op    = GPUStoreOp::STORE;

            auto desc              = GPURenderPassDescriptor{};
            desc.color_attachments = color_att;

            auto command = ctx->cmdlist;
            command.begin_render_pass(desc);
            command.set_viewport(0.0f, 0.0f, 192.0f, 108.0f);
            command.set_scissor_rect(0, 0, 192, 108);
            command.set_pipeline(sky_view_pipeline);
            if (bg.valid()) {
                command.set_bind_group(0, bg);
            }
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });

    // 2. Screen Atmosphere Sky pass
    return builder.add_pass<SkyData>(
        "AtmosphereSkyPass",
        [&](SkyData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_output   = pass_builder.render(params.color_target);
            data.depth_input    = pass_builder.render(params.depth_target);
            data.sky_view_input = pass_builder.sample(sky_view_data.lut_target);
        },
        [this, sky_uniform, depth_load_op = params.depth_load_op, color_load_op = params.color_load_op, clear_color = scene.clear_color, extent = view.render_extent](const SkyData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !atmosphere_pipeline.valid() || atmosphere_pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            auto color_tex    = resources.get<FrameGraphTexture>(data.color_output);
            auto depth_tex    = resources.get<FrameGraphTexture>(data.depth_input);
            auto sky_view_tex = resources.get<FrameGraphTexture>(data.sky_view_input);
            if (!color_tex || !depth_tex || !sky_view_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(sky_uniform);

            Array<GPUBindGroupEntry, 4> entries{};
            entries.at(0).type    = GPUResourceType::BUFFER;
            entries.at(0).binding = 0;
            entries.at(0).buffer  = u_slice;

            entries.at(1).type    = GPUResourceType::TEXTURE;
            entries.at(1).binding = 1;
            entries.at(1).texture = sky_view_tex->view;

            entries.at(2).type    = GPUResourceType::TEXTURE;
            entries.at(2).binding = 2;
            entries.at(2).texture = transmittance_lut_view;

            entries.at(3).type    = GPUResourceType::SAMPLER;
            entries.at(3).binding = 3;
            entries.at(3).sampler = linear_sampler;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = atmosphere_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = color_tex->view;
            color_attachment.clear_value = GPUColor{clear_color.r, clear_color.g, clear_color.b, clear_color.a};
            color_attachment.load_op     = color_load_op;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto depth_attachment              = GPURenderPassDepthStencilAttachment{};
            depth_attachment.view              = depth_tex->view;
            depth_attachment.depth_clear_value = 1.0f;
            depth_attachment.depth_load_op     = depth_load_op;
            depth_attachment.depth_store_op    = GPUStoreOp::STORE;
            depth_attachment.depth_read_only   = (depth_load_op == GPULoadOp::LOAD);

            auto desc                     = GPURenderPassDescriptor{};
            desc.color_attachments        = color_attachment;
            desc.depth_stencil_attachment = depth_attachment;

            auto command = ctx->cmdlist;
            command.begin_render_pass(desc);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            command.set_scissor_rect(0, 0, extent.width, extent.height);
            command.set_pipeline(atmosphere_pipeline);
            command.set_bind_group(0, bg);
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });
}

SkyData SkyPass::add_cubemap(
    FrameGraphBuilder&   builder,
    const RenderView&    view,
    const RenderScene&   scene,
    const SkyPassParams& params,
    GPUTextureViewHandle active_cubemap)
{
    auto cubemap_uniform = make_cubemap_uniform(view, params.exposure, params.rotation);

    return builder.add_pass<SkyData>(
        "CubemapSkyboxPass",
        [&](SkyData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_output = pass_builder.render(params.color_target);
            data.depth_input  = pass_builder.render(params.depth_target);
        },
        [this, cubemap_uniform, active_cubemap, depth_load_op = params.depth_load_op, color_load_op = params.color_load_op, clear_color = scene.clear_color, extent = view.render_extent](const SkyData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !cubemap_pipeline.valid() || cubemap_pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            auto color_tex = resources.get<FrameGraphTexture>(data.color_output);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_input);
            if (!color_tex || !depth_tex || !active_cubemap.valid()) {
                return;
            }

            auto u_slice = ctx->create_uniform(cubemap_uniform);

            Array<GPUBindGroupEntry, 3> entries{};
            entries.at(0).type    = GPUResourceType::BUFFER;
            entries.at(0).binding = 0;
            entries.at(0).buffer  = u_slice;

            entries.at(1).type    = GPUResourceType::TEXTURE;
            entries.at(1).binding = 1;
            entries.at(1).texture = active_cubemap;

            entries.at(2).type    = GPUResourceType::SAMPLER;
            entries.at(2).binding = 2;
            entries.at(2).sampler = linear_sampler;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = cubemap_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = color_tex->view;
            color_attachment.clear_value = GPUColor{clear_color.r, clear_color.g, clear_color.b, clear_color.a};
            color_attachment.load_op     = color_load_op;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto depth_attachment              = GPURenderPassDepthStencilAttachment{};
            depth_attachment.view              = depth_tex->view;
            depth_attachment.depth_clear_value = 1.0f;
            depth_attachment.depth_load_op     = depth_load_op;
            depth_attachment.depth_store_op    = GPUStoreOp::STORE;
            depth_attachment.depth_read_only   = (depth_load_op == GPULoadOp::LOAD);

            auto desc                     = GPURenderPassDescriptor{};
            desc.color_attachments        = color_attachment;
            desc.depth_stencil_attachment = depth_attachment;

            auto command = ctx->cmdlist;
            command.begin_render_pass(desc);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            command.set_scissor_rect(0, 0, extent.width, extent.height);
            command.set_pipeline(cubemap_pipeline);
            command.set_bind_group(0, bg);
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });
}
