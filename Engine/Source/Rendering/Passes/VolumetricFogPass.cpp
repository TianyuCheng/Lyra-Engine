#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/RenderVolume.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/Passes/VolumetricFogPass.h>

using namespace lyra;

namespace
{
    struct alignas(16) VolumetricFogUniform
    {
        Matrix4x4 inv_view_proj;
        Matrix4x4 prev_view_proj;
        Matrix4x4 view;
        Matrix4x4 cloud_light_view_proj;
        Vector4   camera_pos_and_time;
        Vector4   screen_and_fog_planes;
        uint      froxel_dim_and_counts[4];
        Vector4   global_fog_params;
        Vector4   global_fog_color_and_blend;
        Vector4   sun_dir_and_intensity;
        Vector4   sun_color_and_ambient;
        Vector4   ambient_color_and_jitter;
        uint      light_counts[4];
    };

    static_assert(sizeof(VolumetricFogUniform) == 400, "VolumetricFogUniform must be 400 bytes");

    static VolumetricFogUniform build_uniform(
        const VolumetricFogPassParams& params,
        const FroxelGridDesc&          froxel,
        uint                           volume_count,
        uint                           dir_light_count,
        uint                           local_light_count,
        bool                           prev_valid)
    {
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

        const float clamped_far = std::min(
            std::max(params.view.near_plane + 1.0f, params.max_fog_distance),
            std::max(params.view.near_plane + 1.0f, params.view.far_plane));

        VolumetricFogUniform u{};
        u.inv_view_proj              = params.view.inv_view_projection;
        u.prev_view_proj             = params.view.prev_view_projection;
        u.view                       = params.view.view;
        u.cloud_light_view_proj      = params.cloud_light_view_proj;
        u.camera_pos_and_time        = Vector4(params.view.camera_position, params.time);
        u.screen_and_fog_planes      = Vector4(froxel.screen_resolution.x, froxel.screen_resolution.y, froxel.near_plane, clamped_far);
        u.froxel_dim_and_counts[0]   = froxel.grid_x;
        u.froxel_dim_and_counts[1]   = froxel.grid_y;
        u.froxel_dim_and_counts[2]   = froxel.grid_z;
        u.froxel_dim_and_counts[3]   = volume_count;
        u.global_fog_params          = Vector4(params.global_density, params.height_falloff, params.base_height, params.anisotropy);
        u.global_fog_color_and_blend = Vector4(params.global_albedo, std::clamp(params.temporal_blend, 0.0f, 0.98f));
        u.sun_dir_and_intensity      = Vector4(sun_dir, sun_intensity);
        u.sun_color_and_ambient      = Vector4(sun_color, params.scene.ambient_intensity);
        u.ambient_color_and_jitter   = Vector4(params.scene.ambient_color, static_cast<float>(params.view.frame_index));
        u.light_counts[0]            = dir_light_count;
        u.light_counts[1]            = local_light_count;
        u.light_counts[2]            = prev_valid ? 1u : 0u;
        u.light_counts[3]            = params.cloud_shadow_map.valid() ? 1u : 0u;
        return u;
    }
} // namespace

bool VolumetricFogPass::init(
    GPUDevice        in_device,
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

    device              = in_device;
    cached_color_format = color_format;

    // 1. Compute pipelines
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/Fog/VolumetricFogInject.slang";
        desc.compute_entry = "csmain";
        inject_pipeline    = ComputePipelineBuilder(device, compiler)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("volumetric_fog_inject")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/Fog/VolumetricFogLight.slang";
        desc.compute_entry = "csmain";
        light_pipeline     = ComputePipelineBuilder(device, compiler)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("volumetric_fog_light")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/Fog/VolumetricFogIntegrate.slang";
        desc.compute_entry = "csmain";
        integrate_pipeline = ComputePipelineBuilder(device, compiler)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("volumetric_fog_integrate")
                                 .build();
    }

    // 2. Compute composite pipeline: out = fog.rgb + scene_color * fog.a
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/Fog/VolumetricFogComposite.slang";
        desc.compute_entry = "csmain";

        composite_pipeline = ComputePipelineBuilder(device, compiler)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("volumetric_fog_composite")
                                 .build();
    }

    // 3. Linear clamp sampler for 3D froxel lookups
    auto sdesc           = GPUSamplerDescriptor{};
    sdesc.label          = "volumetric_fog_linear_sampler";
    sdesc.min_filter     = GPUFilterMode::LINEAR;
    sdesc.mag_filter     = GPUFilterMode::LINEAR;
    sdesc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
    sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler       = device.create_sampler(sdesc);

    // 4. 1x1 fallback texture when cloud shadows are not active
    {
        GPUTextureDescriptor fdesc{};
        fdesc.label           = "volumetric_fog_fallback_cloud";
        fdesc.size            = {1, 1, 1};
        fdesc.dimension       = GPUTextureDimension::x2D;
        fdesc.format          = GPUTextureFormat::RGBA16FLOAT;
        fdesc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        fdesc.mip_level_count = 1;
        fallback_cloud_tex    = device.create_texture(fdesc);
        fallback_cloud_view   = fallback_cloud_tex.create_view();

        GPUCommandBufferDescriptor cdesc{};
        cdesc.label = "volumetric_fog_fallback_init";
        cdesc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf = device.create_command_buffer(cdesc);
        cmdbuf.resource_barrier(state_transition(
            fallback_cloud_tex,
            undefined_texture_state(),
            shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmdbuf.submit();
        device.wait();
    }

    initialized = inject_pipeline.valid() &&
                  light_pipeline.valid() &&
                  integrate_pipeline.valid() &&
                  composite_pipeline.valid() &&
                  linear_sampler.valid() &&
                  fallback_cloud_view.valid();
    return initialized;
}

void VolumetricFogPass::destroy()
{
    if (!initialized) {
        return;
    }

    device.wait();

    for (uint i = 0; i < 2; ++i) {
        if (history_views[i].valid()) {
            history_views[i].destroy();
            history_views[i] = {};
        }
        if (history_textures[i].valid()) {
            history_textures[i].destroy();
            history_textures[i] = {};
        }
    }
    history_extent = {0, 0, 0};
    history_index  = 0;
    history_valid  = false;

    if (fallback_cloud_view.valid()) {
        fallback_cloud_view.destroy();
        fallback_cloud_view = {};
    }
    if (fallback_cloud_tex.valid()) {
        fallback_cloud_tex.destroy();
        fallback_cloud_tex = {};
    }
    if (linear_sampler.valid()) {
        linear_sampler.destroy();
        linear_sampler = {};
    }
    inject_pipeline.destroy();
    light_pipeline.destroy();
    integrate_pipeline.destroy();
    composite_pipeline.destroy();

    initialized = false;
}

void VolumetricFogPass::reset_history()
{
    history_valid = false;
}

void VolumetricFogPass::ensure_history(GPUExtent3D extent)
{
    if (extent.width == 0 || extent.height == 0 || extent.depth == 0) {
        return;
    }

    if (history_extent.width == extent.width &&
        history_extent.height == extent.height &&
        history_extent.depth == extent.depth &&
        history_textures[0].valid() && history_textures[1].valid()) {
        return;
    }

    device.wait();
    for (uint i = 0; i < 2; ++i) {
        if (history_views[i].valid()) {
            history_views[i].destroy();
            history_views[i] = {};
        }
        if (history_textures[i].valid()) {
            history_textures[i].destroy();
            history_textures[i] = {};
        }
    }

    GPUTextureDescriptor tdesc{};
    tdesc.label           = "volumetric_fog_light_history";
    tdesc.size            = extent;
    tdesc.dimension       = GPUTextureDimension::x3D;
    tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
    tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
    tdesc.mip_level_count = 1;

    GPUTextureViewDescriptor vdesc{};
    vdesc.format            = GPUTextureFormat::RGBA16FLOAT;
    vdesc.dimension         = GPUTextureViewDimension::x3D;
    vdesc.aspect            = GPUTextureAspect::COLOR;
    vdesc.base_mip_level    = 0;
    vdesc.mip_level_count   = 1;
    vdesc.base_array_layer  = 0;
    vdesc.array_layer_count = 1;

    for (uint i = 0; i < 2; ++i) {
        history_textures[i] = device.create_texture(tdesc);
        history_views[i]    = history_textures[i].create_view(vdesc);
    }

    GPUCommandBufferDescriptor cdesc{};
    cdesc.label = "volumetric_fog_history_init";
    cdesc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf = device.create_command_buffer(cdesc);
    for (uint i = 0; i < 2; ++i) {
        cmdbuf.resource_barrier(state_transition(
            history_textures[i],
            undefined_texture_state(),
            shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
    }
    cmdbuf.submit();
    device.wait();

    history_extent = extent;
    history_index  = 0;
    history_valid  = false;
}

VolumetricFogPassData VolumetricFogPass::add(FrameGraphBuilder& builder, const VolumetricFogPassParams& params)
{
    VolumetricFogPassData result{};
    if (!valid() || !params.color_target.valid() || !params.depth_target.valid() ||
        params.view.render_extent.width == 0 || params.view.render_extent.height == 0) {
        result.color_output = params.color_target;
        return result;
    }

    FroxelGridConfig cfg{};
    cfg.tile_size_x        = std::max(4u, params.tile_size);
    cfg.tile_size_y        = std::max(4u, params.tile_size);
    cfg.depth_slices       = std::max(8u, params.depth_slices);
    cfg.depth_distribution = FroxelDepthDistribution::EXPONENTIAL;

    const FroxelGridDesc froxel = FroxelGridDesc::from_view(params.view, cfg);
    const GPUExtent3D    froxel_extent{froxel.grid_x, froxel.grid_y, froxel.grid_z};

    ensure_history(froxel_extent);
    if (!history_textures[0].valid() || !history_textures[1].valid()) {
        result.color_output = params.color_target;
        return result;
    }

    const uint read_idx   = history_index;
    const uint write_idx  = history_index ^ 1u;
    const bool prev_valid = history_valid;
    history_index         = write_idx;
    history_valid         = true;

    FrameGraphTexture imported_in{};
    imported_in.texture = history_textures[read_idx];
    imported_in.view    = history_views[read_idx];
    imported_in.format  = GPUTextureFormat::RGBA16FLOAT;
    auto hist_in_h      = builder.import(imported_in);

    FrameGraphTexture imported_out{};
    imported_out.texture = history_textures[write_idx];
    imported_out.view    = history_views[write_idx];
    imported_out.format  = GPUTextureFormat::RGBA16FLOAT;
    auto hist_out_h      = builder.import(imported_out);

    // Stage 1: Inject Media
    auto inject_data = builder.add_pass<VolumetricFogPassData>(
        "VolumetricFogInject",
        [&](VolumetricFogPassData& data, FrameGraphPassBuilder& pb) {
            GPUTextureDescriptor tdesc{};
            tdesc.label           = "volumetric_fog_media";
            tdesc.size            = froxel_extent;
            tdesc.dimension       = GPUTextureDimension::x3D;
            tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            tdesc.mip_level_count = 1;
            data.media_tex        = pb.create<FrameGraphTexture>(tdesc);

            tdesc.label       = "volumetric_fog_emission";
            data.emission_tex = pb.create<FrameGraphTexture>(tdesc);

            data.media_tex    = pb.write(data.media_tex);
            data.emission_tex = pb.write(data.emission_tex);
        },
        [this, params, froxel, prev_valid](const VolumetricFogPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto media_tex    = resources.get<FrameGraphTexture>(data.media_tex);
            auto emission_tex = resources.get<FrameGraphTexture>(data.emission_tex);
            if (!media_tex || !emission_tex) {
                return;
            }

            SceneVolumes sv{};
            sv.init(params.scene.volumes, *ctx->arena, ctx->device);

            const auto u       = build_uniform(params, froxel, sv.volume_count, 0u, 0u, prev_valid);
            auto       u_slice = ctx->create_uniform(u);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = sv.volumes_slice;

            entries[2].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = media_tex->view;

            entries[3].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = emission_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "volumetric_fog_inject_bg";
            bg_desc.layout  = inject_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(inject_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (froxel.grid_x + 7u) / 8u,
                (froxel.grid_y + 7u) / 8u,
                froxel.grid_z);
        });

    // Stage 2: Light Scattering + Temporal Reprojection
    auto light_data = builder.add_pass<VolumetricFogPassData>(
        "VolumetricFogLight",
        [&](VolumetricFogPassData& data, FrameGraphPassBuilder& pb) {
            data.media_tex     = pb.sample(inject_data.media_tex);
            data.emission_tex  = pb.sample(inject_data.emission_tex);
            data.light_in_tex  = pb.sample(hist_in_h);
            data.light_out_tex = pb.write(hist_out_h);
            if (params.cloud_shadow_map.valid()) {
                data.cloud_shadow_tex = pb.sample(params.cloud_shadow_map);
            }
        },
        [this, params, froxel, prev_valid](const VolumetricFogPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto media_tex    = resources.get<FrameGraphTexture>(data.media_tex);
            auto emission_tex = resources.get<FrameGraphTexture>(data.emission_tex);
            auto light_in     = resources.get<FrameGraphTexture>(data.light_in_tex);
            auto light_out    = resources.get<FrameGraphTexture>(data.light_out_tex);
            if (!media_tex || !emission_tex || !light_in || !light_out) {
                return;
            }

            SceneLighting sl{};
            if (ctx->scene_lighting && ctx->scene_lighting->valid()) {
                sl = *ctx->scene_lighting;
            } else {
                sl.init(params.scene, *ctx->arena, ctx->device);
            }

            const auto u       = build_uniform(params, froxel, static_cast<uint>(params.scene.volumes.size()), sl.directional_light_count, sl.local_light_count, prev_valid);
            auto       u_slice = ctx->create_uniform(u);

            GPUTextureView cloud_shadow_view = fallback_cloud_view;
            if (data.cloud_shadow_tex.valid()) {
                if (auto cs_tex = resources.get<FrameGraphTexture>(data.cloud_shadow_tex)) {
                    if (cs_tex->view.valid()) {
                        cloud_shadow_view = cs_tex->view;
                    }
                }
            }

            Array<GPUBindGroupEntry, 8> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = media_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = emission_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = light_in->view;

            entries[4].type    = GPUResourceType::SAMPLER;
            entries[4].binding = 4;
            entries[4].sampler = linear_sampler;

            entries[5].type    = GPUResourceType::BUFFER;
            entries[5].binding = 5;
            entries[5].buffer  = sl.lights_slice;

            entries[6].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = light_out->view;

            entries[7].type    = GPUResourceType::TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = cloud_shadow_view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "volumetric_fog_light_bg";
            bg_desc.layout  = light_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(light_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (froxel.grid_x + 7u) / 8u,
                (froxel.grid_y + 7u) / 8u,
                froxel.grid_z);
        });

    // Stage 3: Front-to-Back Integration
    auto accum_data = builder.add_pass<VolumetricFogPassData>(
        "VolumetricFogIntegrate",
        [&](VolumetricFogPassData& data, FrameGraphPassBuilder& pb) {
            GPUTextureDescriptor tdesc{};
            tdesc.label           = "volumetric_fog_accum";
            tdesc.size            = froxel_extent;
            tdesc.dimension       = GPUTextureDimension::x3D;
            tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            tdesc.mip_level_count = 1;
            data.accum_tex        = pb.create<FrameGraphTexture>(tdesc);

            data.light_out_tex = pb.sample(light_data.light_out_tex);
            data.accum_tex     = pb.write(data.accum_tex);
        },
        [this, params, froxel, prev_valid](const VolumetricFogPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            auto light_tex = resources.get<FrameGraphTexture>(data.light_out_tex);
            auto accum_tex = resources.get<FrameGraphTexture>(data.accum_tex);
            if (!light_tex || !accum_tex) {
                return;
            }

            const auto u       = build_uniform(params, froxel, 0u, 0u, 0u, prev_valid);
            auto       u_slice = ctx->create_uniform(u);

            Array<GPUBindGroupEntry, 3> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = light_tex->view;

            entries[2].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = accum_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "volumetric_fog_integrate_bg";
            bg_desc.layout  = integrate_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(integrate_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (froxel.grid_x + 7u) / 8u,
                (froxel.grid_y + 7u) / 8u,
                1u);
        });

    // Stage 4: Composite onto SceneTargets::color
    return builder.add_pass<VolumetricFogPassData>(
        "VolumetricFogComposite",
        [&](VolumetricFogPassData& data, FrameGraphPassBuilder& pb) {
            GPUTextureDescriptor odesc{};
            odesc.label           = "volumetric_fog_output";
            odesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1u};
            odesc.dimension       = GPUTextureDimension::x2D;
            odesc.format          = cached_color_format;
            odesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            odesc.mip_level_count = 1;

            data.accum_tex    = pb.sample(accum_data.accum_tex);
            data.depth_tex    = pb.sample(params.depth_target);
            data.color_input  = pb.sample(params.color_target);
            data.color_output = pb.create<FrameGraphTexture>(odesc);
            data.color_output = pb.write(data.color_output);
        },
        [this, params, froxel, prev_valid](const VolumetricFogPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            auto accum_tex = resources.get<FrameGraphTexture>(data.accum_tex);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            auto color_in  = resources.get<FrameGraphTexture>(data.color_input);
            auto color_out = resources.get<FrameGraphTexture>(data.color_output);
            if (!accum_tex || !depth_tex || !color_in || !color_out) {
                return;
            }

            const auto u       = build_uniform(params, froxel, 0u, 0u, 0u, prev_valid);
            auto       u_slice = ctx->create_uniform(u);

            Array<GPUBindGroupEntry, 6> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = accum_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = depth_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = color_in->view;

            entries[4].type    = GPUResourceType::SAMPLER;
            entries[4].binding = 4;
            entries[4].sampler = linear_sampler;

            entries[5].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = color_out->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "volumetric_fog_composite_bg";
            bg_desc.layout  = composite_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(composite_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (params.view.render_extent.width + 7u) / 8u,
                (params.view.render_extent.height + 7u) / 8u,
                1u);
        });
}
