#include <Lyra/Rendering/Passes/VoxelGIPass.h>

using namespace lyra;

/**
 * @brief GPU uniform layout matching `VoxelGIParams` in `sys://Shaders/GI/VoxelGICommon.slang`.
 */
struct alignas(16) VoxelGIUniform
{
    Matrix4x4 inv_view_proj = Matrix4x4(1.0f);
    Matrix4x4 view_proj     = Matrix4x4(1.0f);
    Vector4   cascade_origin_size[VoxelGIPass::MAX_CASCADES]{};
    Vector4   sun_dir_intensity   = Vector4(0.3f, 0.8f, 0.5f, 3.0f);
    Vector4   sun_color_ambient   = Vector4(1.0f, 0.95f, 0.85f, 1.0f);
    Vector4   ambient_color_pad   = Vector4(0.03f, 0.03f, 0.03f, 0.0f);
    Vector4   camera_pos_trace    = Vector4(0.0f, 0.0f, 0.0f, 64.0f);
    Vector2   screen_res          = Vector2(1.0f, 1.0f);
    uint      clipmap_res         = 64u;
    uint      cascade_count       = 4u;
    uint      proxy_count         = 0u;
    uint      diffuse_cones       = 6u;
    float     diffuse_intensity   = 1.0f;
    float     specular_intensity  = 1.0f;
    float     normal_offset       = 1.5f;
    uint      enable_specular     = 1u;
    uint      enable_multi_bounce = 0u;
    uint      frame_index         = 0u;
};

/**
 * @brief GPU proxy AABB layout matching `GPUVoxelProxy` in `sys://Shaders/GI/VoxelGICommon.slang`.
 */
struct alignas(16) GPUVoxelProxy
{
    Vector4 aabb_min_pad = Vector4(0.0f);
    Vector4 aabb_max_pad = Vector4(0.0f);
    Vector4 albedo_pad   = Vector4(0.5f, 0.5f, 0.5f, 0.0f);
    Vector4 emissive_pad = Vector4(0.0f);
};

struct ResolvePushConstants
{
    uint cascade_index = 0u;
    uint _pad0         = 0u;
    uint _pad1         = 0u;
    uint _pad2         = 0u;
};

struct AnisoMipPushConstants
{
    uint dst_res   = 1u;
    uint dir_index = 0u;
    uint _pad0     = 0u;
    uint _pad1     = 0u;
};

struct ConeTracePushConstants
{
    uint cascade_index  = 0u;
    uint has_normal_tex = 0u;
    uint _pad1          = 0u;
    uint _pad2          = 0u;
};

static uint sanitize_clipmap_resolution(uint res)
{
    if (res <= 32u) {
        return 32u;
    }
    if (res <= 64u) {
        return 64u;
    }
    return 128u;
}

static uint compute_aniso_mip_count(uint res)
{
    uint half_res = std::max(1u, res >> 1u);
    uint mips     = 1u;
    while (half_res > 1u) {
        half_res >>= 1u;
        ++mips;
    }
    return mips;
}

static VoxelGIUniform build_uniform(
    const VoxelGIPassParams& params,
    uint                     res,
    uint                     cascades,
    uint                     proxy_count,
    uint                     frame_index)
{
    VoxelGIUniform u{};
    u.view_proj     = params.view.view_projection;
    u.inv_view_proj = params.view.inv_view_projection;

    const float   base_size = std::clamp(params.base_voxel_size, 0.05f, 4.0f);
    const Vector3 cam_pos   = params.view.camera_position;
    for (uint c = 0u; c < cascades; ++c) {
        const float voxel_size = base_size * static_cast<float>(1u << c);
        const float extent     = voxel_size * static_cast<float>(res);
        // Snap clipmap center to voxel grid to avoid shimmering during camera motion
        const Vector3 snapped_center = glm::floor(cam_pos / voxel_size) * voxel_size;
        const Vector3 origin         = snapped_center - Vector3(extent * 0.5f);
        u.cascade_origin_size[c]     = Vector4(origin, voxel_size);
    }

    const float exposure_scale = (params.view.exposure_scale > 0.0f) ? params.view.exposure_scale : (1.0f / (1.2f * 8192.0f));
    Vector3     sun_dir        = glm::normalize(Vector3(0.3f, 0.8f, 0.5f));
    Vector3     sun_color      = Vector3(1.0f, 0.95f, 0.85f);
    float       sun_intensity  = 0.0f;
    if (!params.scene.directional_lights.empty()) {
        const auto& dl = params.scene.directional_lights[0];
        if (glm::length(dl.direction) > 1e-4f) {
            sun_dir = -glm::normalize(dl.direction);
        }
        sun_color     = dl.color;
        sun_intensity = std::max(dl.intensity * exposure_scale, 0.0f);
    }

    u.sun_dir_intensity = Vector4(sun_dir, sun_intensity);
    u.sun_color_ambient = Vector4(sun_color, params.scene.ambient_intensity);
    u.ambient_color_pad = Vector4(params.scene.ambient_color, params.time);
    u.camera_pos_trace  = Vector4(cam_pos, std::clamp(params.max_trace_distance, 4.0f, 256.0f));
    u.screen_res        = Vector2(
        static_cast<float>(std::max(1u, params.view.render_extent.width)),
        static_cast<float>(std::max(1u, params.view.render_extent.height)));
    u.clipmap_res         = res;
    u.cascade_count       = cascades;
    u.proxy_count         = proxy_count;
    u.diffuse_cones       = std::clamp(params.diffuse_cones, 3u, 12u);
    u.diffuse_intensity   = std::max(0.0f, params.diffuse_intensity);
    u.specular_intensity  = std::max(0.0f, params.specular_intensity);
    u.normal_offset       = std::clamp(params.normal_offset, 0.0f, 4.0f);
    u.enable_specular     = params.enable_specular ? 1u : 0u;
    u.enable_multi_bounce = params.enable_multi_bounce ? 1u : 0u;
    u.frame_index         = frame_index;
    return u;
}

bool VoxelGIPass::init(
    GPUDevice        in_device,
    Compiler         compiler,
    GPUTextureFormat color_format,
    ShaderCache*     shader_cache,
    FileLoader*      file_loader)
{
    if (valid()) {
        if (cached_color_format == color_format) {
            return true;
        }
        destroy();
    }

    device              = in_device;
    cached_color_format = color_format;

    if (!device.valid()) {
        return false;
    }

    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/VoxelClear.slang";
        desc.compute_entry = "csmain";
        clear_pipeline     = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("voxel_gi_clear")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module            = "sys://Shaders/GI/VoxelInjectScreen.slang";
        desc.compute_entry     = "csmain";
        inject_screen_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                     .with_shader_cache(shader_cache)
                                     .with_shader(desc)
                                     .with_label("voxel_gi_inject_screen")
                                     .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/VoxelResolve.slang";
        desc.compute_entry = "csmain";
        resolve_pipeline   = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("voxel_gi_resolve")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/VoxelAnisoMip.slang";
        desc.compute_entry = "csmain";
        aniso_mip_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("voxel_gi_aniso_mip")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module         = "sys://Shaders/GI/VoxelConeTrace.slang";
        desc.compute_entry  = "csmain";
        cone_trace_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                  .with_shader_cache(shader_cache)
                                  .with_shader(desc)
                                  .with_label("voxel_gi_cone_trace")
                                  .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/VoxelComposite.slang";
        desc.compute_entry = "csmain";
        composite_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("voxel_gi_composite")
                                 .build();
    }

    GPUSamplerDescriptor sdesc{};
    sdesc.label          = "voxel_gi_linear_sampler";
    sdesc.min_filter     = GPUFilterMode::LINEAR;
    sdesc.mag_filter     = GPUFilterMode::LINEAR;
    sdesc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
    sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler       = device.create_sampler(sdesc);

    return valid();
}

void VoxelGIPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    destroy_clipmap();
    linear_sampler.destroy();
    composite_pipeline.destroy();
    cone_trace_pipeline.destroy();
    aniso_mip_pipeline.destroy();
    resolve_pipeline.destroy();
    inject_screen_pipeline.destroy();
    clear_pipeline.destroy();
}

void VoxelGIPass::reset_history()
{
    frame_index = 0u;
}

void VoxelGIPass::destroy_clipmap()
{
    for (uint c = 0u; c < MAX_CASCADES; ++c) {
        radiance_views[c].destroy();
        radiance_textures[c].destroy();
        for (uint d = 0u; d < ANISO_DIRS; ++d) {
            for (auto& mv : aniso_mip_views[c][d]) {
                mv.destroy();
            }
            aniso_mip_views[c][d].clear();
            aniso_full_views[c][d].destroy();
            aniso_textures[c][d].destroy();
        }
    }
    accum_buffer.destroy();
    cached_resolution   = 0u;
    cached_cascades     = 0u;
    cached_aniso_mips   = 0u;
    clipmap_initialized = false;
}

void VoxelGIPass::ensure_clipmap(uint resolution, uint cascade_count)
{
    if (cached_resolution == resolution &&
        cached_cascades == cascade_count &&
        accum_buffer.valid()) {
        return;
    }

    destroy_clipmap();

    cached_resolution = resolution;
    cached_cascades   = cascade_count;
    cached_aniso_mips = compute_aniso_mip_count(resolution);

    const GPUSize64     voxel_count = static_cast<GPUSize64>(resolution) * resolution * resolution;
    GPUBufferDescriptor bdesc{};
    bdesc.label  = "voxel_gi_accum_buffer";
    bdesc.size   = static_cast<GPUSize64>(cascade_count) * voxel_count * 4u * sizeof(uint);
    bdesc.usage  = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
    accum_buffer = device.create_buffer(bdesc);

    const uint half_res = std::max(1u, resolution >> 1u);

    GPUCommandBufferDescriptor cdesc{};
    cdesc.label = "voxel_gi_clipmap_init";
    cdesc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf = device.create_command_buffer(cdesc);

    for (uint c = 0u; c < cascade_count; ++c) {
        GPUTextureDescriptor rdesc{};
        rdesc.label           = "voxel_gi_radiance";
        rdesc.size            = {resolution, resolution, resolution};
        rdesc.dimension       = GPUTextureDimension::x3D;
        rdesc.format          = GPUTextureFormat::RGBA16FLOAT;
        rdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
        rdesc.mip_level_count = 1;
        radiance_textures[c]  = device.create_texture(rdesc);
        radiance_views[c]     = radiance_textures[c].create_view();

        cmdbuf.resource_barrier(state_transition(
            radiance_textures[c],
            undefined_texture_state(),
            shader_resource_texture_state(GPUBarrierSync::COMPUTE)));

        for (uint d = 0u; d < ANISO_DIRS; ++d) {
            GPUTextureDescriptor adesc{};
            adesc.label           = "voxel_gi_aniso";
            adesc.size            = {half_res, half_res, half_res};
            adesc.dimension       = GPUTextureDimension::x3D;
            adesc.format          = GPUTextureFormat::RGBA16FLOAT;
            adesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            adesc.mip_level_count = cached_aniso_mips;
            aniso_textures[c][d]  = device.create_texture(adesc);

            GPUTextureViewDescriptor full_vdesc{};
            full_vdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            full_vdesc.dimension       = GPUTextureViewDimension::x3D;
            full_vdesc.aspect          = GPUTextureAspect::COLOR;
            full_vdesc.base_mip_level  = 0;
            full_vdesc.mip_level_count = cached_aniso_mips;
            aniso_full_views[c][d]     = aniso_textures[c][d].create_view(full_vdesc);

            aniso_mip_views[c][d].resize(cached_aniso_mips);
            for (uint m = 0u; m < cached_aniso_mips; ++m) {
                GPUTextureViewDescriptor mvdesc{};
                mvdesc.format            = GPUTextureFormat::RGBA16FLOAT;
                mvdesc.dimension         = GPUTextureViewDimension::x3D;
                mvdesc.aspect            = GPUTextureAspect::COLOR;
                mvdesc.base_mip_level    = m;
                mvdesc.mip_level_count   = 1;
                aniso_mip_views[c][d][m] = aniso_textures[c][d].create_view(mvdesc);
            }

            cmdbuf.resource_barrier(state_transition(
                aniso_textures[c][d],
                undefined_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                0,
                1,
                0,
                cached_aniso_mips));
        }
    }

    cmdbuf.submit();
    device.wait();
}

VoxelGIPassData VoxelGIPass::add(FrameGraphBuilder& builder, const VoxelGIPassParams& params)
{
    VoxelGIPassData result{};
    if (!valid() || !params.color_target.valid() || !params.depth_target.valid() ||
        params.view.render_extent.width == 0 || params.view.render_extent.height == 0) {
        result.color_output = params.color_target;
        return result;
    }

    const uint res      = sanitize_clipmap_resolution(params.clipmap_resolution);
    const uint cascades = std::clamp(params.cascade_count, 1u, MAX_CASCADES);
    ensure_clipmap(res, cascades);

    if (!accum_buffer.valid()) {
        result.color_output = params.color_target;
        return result;
    }

    // Import persistent accum buffer, radiance cascades, and anisotropic cascade textures into FrameGraph
    FrameGraphBuffer imported_accum{};
    imported_accum.buffer = accum_buffer;
    imported_accum.size   = accum_buffer.size;
    imported_accum.state  = unordered_access_buffer_state(GPUBarrierSync::COMPUTE);
    auto accum_buf_h      = builder.import(imported_accum);

    Array<FrameGraphHandle<FrameGraphTexture>, MAX_CASCADES>                    radiance_handles{};
    Array<Array<FrameGraphHandle<FrameGraphTexture>, ANISO_DIRS>, MAX_CASCADES> aniso_handles{};
    const auto                                                                  init_tex_state = clipmap_initialized
                                                                                                     ? shader_resource_texture_state(GPUBarrierSync::COMPUTE)
                                                                                                     : undefined_texture_state();
    clipmap_initialized                                                                        = true;

    for (uint c = 0u; c < cascades; ++c) {
        FrameGraphTexture imported_rad{};
        imported_rad.texture = radiance_textures[c];
        imported_rad.view    = radiance_views[c];
        imported_rad.format  = GPUTextureFormat::RGBA16FLOAT;
        imported_rad.state   = init_tex_state;
        radiance_handles[c]  = builder.import(imported_rad);

        for (uint d = 0u; d < ANISO_DIRS; ++d) {
            FrameGraphTexture imported_aniso{};
            imported_aniso.texture = aniso_textures[c][d];
            imported_aniso.view    = aniso_full_views[c][d];
            imported_aniso.format  = GPUTextureFormat::RGBA16FLOAT;
            imported_aniso.levels  = cached_aniso_mips;
            imported_aniso.state   = init_tex_state;
            aniso_handles[c][d]    = builder.import(imported_aniso);
        }
    }

    const uint current_frame = frame_index++;
    const usize avail_meshes = params.has_visibility ? params.visible_mesh_indices.size() : params.scene.meshes.size();
    const uint  proxy_count  = static_cast<uint>(std::min<usize>(avail_meshes, 512));
    Vector<uint> proxy_indices;
    if (params.has_visibility) {
        proxy_indices.assign(params.visible_mesh_indices.begin(), params.visible_mesh_indices.begin() + proxy_count);
    }
    const auto uniform_data  = build_uniform(params, res, cascades, proxy_count, current_frame);

    // Stage 1: Clear atomic voxel accumulation buffer
    auto clear_data = builder.add_pass<VoxelGIPassData>(
        "VoxelGIClear",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.accum_buf = pb.write(accum_buf_h);
        },
        [this, uniform_data, res](const VoxelGIPassData& /*data*/, FrameGraphResources& /*resources*/, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 2> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(accum_buffer, 0, accum_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "voxel_gi_clear_bg";
            bg_desc.layout  = clear_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(clear_pipeline);
            command.set_bind_group(0, bg);
            const uint groups = (res + 3u) / 4u;
            command.dispatch_workgroups(groups, groups, groups);
            command.resource_barrier(state_transition(
                accum_buffer,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
        });

    // Stage 2: Inject screen-space direct lighting & depth into clipmap cascades
    auto inject_data = builder.add_pass<VoxelGIPassData>(
        "VoxelGIInjectScreen",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input = pb.sample(params.color_target);
            data.depth_tex   = pb.sample(params.depth_target);
            data.accum_buf   = pb.write(clear_data.accum_buf);
        },
        [this, params, uniform_data](const VoxelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto color_tex = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            if (!color_tex || !depth_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = color_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = depth_tex->view;

            entries[3].type    = GPUResourceType::BUFFER;
            entries[3].binding = 3;
            entries[3].buffer  = GPUBufferSlice(accum_buffer, 0, accum_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "voxel_gi_inject_screen_bg";
            bg_desc.layout  = inject_screen_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(inject_screen_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (params.view.render_extent.width + 7u) / 8u,
                (params.view.render_extent.height + 7u) / 8u,
                1u);
            command.resource_barrier(state_transition(
                accum_buffer,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));
        });

    // Stage 3: Resolve atomic accumulation buffer + off-screen scene proxies into radiance mip 0
    auto resolve_data = builder.add_pass<VoxelGIPassData>(
        "VoxelGIResolve",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.accum_buf = pb.read(inject_data.accum_buf);
            for (uint c = 0u; c < cascades; ++c) {
                data.radiance_cascades[c] = pb.write(radiance_handles[c]);
            }
        },
        [this, params, uniform_data, res, cascades, proxy_count, proxy_indices = std::move(proxy_indices)](const VoxelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }

            Vector<GPUVoxelProxy> proxies;
            proxies.reserve(std::max<uint>(1u, proxy_count));
            for (uint i = 0u; i < proxy_count; ++i) {
                const uint mesh_idx = params.has_visibility ? proxy_indices[i] : i;
                if (mesh_idx >= static_cast<uint>(params.scene.meshes.size())) {
                    continue;
                }
                const auto&   mesh = params.scene.meshes[mesh_idx];
                GPUVoxelProxy p{};
                p.aabb_min_pad = Vector4(mesh.world_bounds.min, 0.0f);
                p.aabb_max_pad = Vector4(mesh.world_bounds.max, 0.0f);
                p.albedo_pad   = Vector4(Vector3(mesh.material_params.base_color), mesh.material_params.metallic);
                p.emissive_pad = mesh.material_params.emissive;
                proxies.push_back(p);
            }
            if (proxies.empty()) {
                proxies.push_back(GPUVoxelProxy{});
            }

            auto u_slice = ctx->create_uniform(uniform_data);
            auto p_slice = ctx->arena->create_uniform(proxies.data(), proxies.size() * sizeof(GPUVoxelProxy), 256, ctx->device);

            auto command = ctx->cmdlist;
            command.set_pipeline(resolve_pipeline);
            const uint groups = (res + 3u) / 4u;

            for (uint c = 0u; c < cascades; ++c) {
                auto rad_tex = resources.get<FrameGraphTexture>(data.radiance_cascades[c]);
                if (!rad_tex) {
                    continue;
                }

                Array<GPUBindGroupEntry, 4> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = u_slice;

                entries[1].type    = GPUResourceType::BUFFER;
                entries[1].binding = 1;
                entries[1].buffer  = GPUBufferSlice(accum_buffer, 0, accum_buffer.size);

                entries[2].type    = GPUResourceType::BUFFER;
                entries[2].binding = 2;
                entries[2].buffer  = p_slice;

                entries[3].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[3].binding = 3;
                entries[3].texture = rad_tex->view;

                GPUBindGroupDescriptor bg_desc{};
                bg_desc.label   = "voxel_gi_resolve_bg";
                bg_desc.layout  = resolve_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                ResolvePushConstants push{};
                push.cascade_index = c;

                command.set_bind_group(0, bg);
                command.set_immediates(0, push);
                command.dispatch_workgroups(groups, groups, groups);
            }
            command.resource_barrier(state_transition(
                accum_buffer,
                shader_resource_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
        });

    // Stage 4: Build 6-direction anisotropic mipmaps per cascade
    auto mip_data = builder.add_pass<VoxelGIPassData>(
        "VoxelGIAnisoMip",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            for (uint c = 0u; c < cascades; ++c) {
                data.radiance_cascades[c] = pb.sample(resolve_data.radiance_cascades[c]);
                for (uint d = 0u; d < ANISO_DIRS; ++d) {
                    data.aniso_cascades[c][d] = pb.write(aniso_handles[c][d]);
                }
            }
        },
        [this, res, cascades](const VoxelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }

            auto command = ctx->cmdlist;
            command.set_pipeline(aniso_mip_pipeline);

            for (uint c = 0u; c < cascades; ++c) {
                auto rad_tex = resources.get<FrameGraphTexture>(data.radiance_cascades[c]);
                if (!rad_tex) {
                    continue;
                }

                for (uint d = 0u; d < ANISO_DIRS; ++d) {
                    for (uint mip = 0u; mip < cached_aniso_mips; ++mip) {
                        const uint                 dst_res = std::max(1u, (res >> 1u) >> mip);
                        const GPUTextureViewHandle src_view =
                            (mip == 0u) ? rad_tex->view : aniso_mip_views[c][d][mip - 1u].handle;
                        const GPUTextureViewHandle dst_view = aniso_mip_views[c][d][mip].handle;

                        Array<GPUBindGroupEntry, 2> entries{};
                        entries[0].type    = GPUResourceType::TEXTURE;
                        entries[0].binding = 0;
                        entries[0].texture = src_view;

                        entries[1].type    = GPUResourceType::STORAGE_TEXTURE;
                        entries[1].binding = 1;
                        entries[1].texture = dst_view;

                        GPUBindGroupDescriptor bg_desc{};
                        bg_desc.label   = "voxel_gi_aniso_mip_bg";
                        bg_desc.layout  = aniso_mip_pipeline.layout.get_bind_group_layout(0);
                        bg_desc.entries = entries;
                        auto bg         = ctx->allocate(bg_desc);

                        AnisoMipPushConstants push{};
                        push.dst_res   = dst_res;
                        push.dir_index = d;

                        command.set_bind_group(0, bg);
                        command.set_immediates(0, push);
                        const uint groups = (dst_res + 3u) / 4u;
                        command.dispatch_workgroups(groups, groups, groups);

                        if (mip + 1u < cached_aniso_mips) {
                            command.resource_barrier(state_transition(
                                aniso_textures[c][d],
                                unordered_access_texture_state(GPUBarrierSync::COMPUTE),
                                shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                                0,
                                1,
                                mip,
                                1));
                        }
                    }

                    // Restore mips 0..N-2 to UNORDERED_ACCESS so all mips match FrameGraph's GENERAL state
                    if (cached_aniso_mips > 1u) {
                        command.resource_barrier(state_transition(
                            aniso_textures[c][d],
                            shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                            unordered_access_texture_state(GPUBarrierSync::COMPUTE),
                            0,
                            1,
                            0,
                            cached_aniso_mips - 1u));
                    }
                }
            }
        });

    // Stage 5: Diffuse & specular voxel cone tracing across cascades
    auto cone_data = builder.add_pass<VoxelGIPassData>(
        "VoxelGIConeTrace",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.depth_tex = pb.sample(params.depth_target);
            if (params.normal_target.valid()) {
                data.normal_tex = pb.sample(params.normal_target);
            }
            for (uint c = 0u; c < cascades; ++c) {
                for (uint d = 0u; d < ANISO_DIRS; ++d) {
                    data.aniso_cascades[c][d] = pb.sample(mip_data.aniso_cascades[c][d]);
                }
            }

            GPUTextureDescriptor gdesc{};
            gdesc.label           = "voxel_gi_accum";
            gdesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1};
            gdesc.dimension       = GPUTextureDimension::x2D;
            gdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            gdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            gdesc.mip_level_count = 1;
            data.gi_accum_tex     = pb.create<FrameGraphTexture>(gdesc);
            data.gi_accum_tex     = pb.write(data.gi_accum_tex);
        },
        [this, params, uniform_data, cascades](const VoxelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto depth_tex  = resources.get<FrameGraphTexture>(data.depth_tex);
            auto normal_tex = data.normal_tex.valid() ? resources.get<FrameGraphTexture>(data.normal_tex) : nullptr;
            auto gi_tex     = resources.get<FrameGraphTexture>(data.gi_accum_tex);
            if (!depth_tex || !gi_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(uniform_data);

            auto command = ctx->cmdlist;
            command.set_pipeline(cone_trace_pipeline);

            const uint gx = (params.view.render_extent.width + 7u) / 8u;
            const uint gy = (params.view.render_extent.height + 7u) / 8u;

            for (uint c = 0u; c < cascades; ++c) {
                Array<GPUBindGroupEntry, 11> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = u_slice;

                entries[1].type    = GPUResourceType::TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = depth_tex->view;

                entries[2].type    = GPUResourceType::SAMPLER;
                entries[2].binding = 2;
                entries[2].sampler = linear_sampler;

                for (uint d = 0u; d < ANISO_DIRS; ++d) {
                    entries[3u + d].type    = GPUResourceType::TEXTURE;
                    entries[3u + d].binding = 3u + d;
                    entries[3u + d].texture = aniso_full_views[c][d];
                }

                entries[9].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[9].binding = 9;
                entries[9].texture = gi_tex->view;

                entries[10].type    = GPUResourceType::TEXTURE;
                entries[10].binding = 10;
                entries[10].texture = normal_tex ? normal_tex->view : depth_tex->view;

                GPUBindGroupDescriptor bg_desc{};
                bg_desc.label   = "voxel_gi_cone_trace_bg";
                bg_desc.layout  = cone_trace_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                ConeTracePushConstants push{};
                push.cascade_index  = c;
                push.has_normal_tex = normal_tex ? 1u : 0u;

                command.set_bind_group(0, bg);
                command.set_immediates(0, push);
                command.dispatch_workgroups(gx, gy, 1u);

                if (c + 1u < cascades) {
                    command.resource_barrier(state_transition(
                        gi_tex->texture,
                        unordered_access_texture_state(GPUBarrierSync::COMPUTE),
                        unordered_access_texture_state(GPUBarrierSync::COMPUTE)));
                }
            }
        });

    // Stage 6: Composite indirect GI onto scene color target
    return builder.add_pass<VoxelGIPassData>(
        "VoxelGIComposite",
        [&](VoxelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input  = pb.sample(params.color_target);
            data.depth_tex    = pb.sample(params.depth_target);
            data.gi_accum_tex = pb.sample(cone_data.gi_accum_tex);

            GPUTextureDescriptor odesc{};
            odesc.label            = "voxel_gi_color_out";
            odesc.size             = {params.view.render_extent.width, params.view.render_extent.height, 1};
            odesc.dimension        = GPUTextureDimension::x2D;
            odesc.format           = cached_color_format;
            odesc.usage            = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::COPY_SRC;
            odesc.mip_level_count  = 1;
            data.color_output      = pb.create<FrameGraphTexture>(odesc);
            data.color_output      = pb.write(data.color_output);
            data.radiance_cascades = cone_data.radiance_cascades;
        },
        [this, params, uniform_data](const VoxelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto in_tex    = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            auto gi_tex    = resources.get<FrameGraphTexture>(data.gi_accum_tex);
            auto out_tex   = resources.get<FrameGraphTexture>(data.color_output);
            if (!in_tex || !depth_tex || !gi_tex || !out_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 5> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = in_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = depth_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = gi_tex->view;

            entries[4].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = out_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "voxel_gi_composite_bg";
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
