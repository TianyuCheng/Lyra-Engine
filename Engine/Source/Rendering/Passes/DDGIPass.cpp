#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/Passes/DDGIPass.h>

using namespace lyra;

struct DDGIUniform
{
    Matrix4x4 inv_view_proj;
    Matrix4x4 view_proj;
    Vector4   camera_pos_max_dist;
    Vector4   volume_origin_spacing;
    Vector4i  probe_counts_rays;
    Vector4i  scroll_offset_frame;
    Vector4i  scroll_delta_count;
    Vector4   sun_dir_intensity;
    Vector4   sun_color_hysteresis;
    Vector4   ambient_color_bias;
    Vector2   screen_res;
    float     indirect_intensity;
    float     chebyshev_bias;
    float     irradiance_gamma;
    uint      flags;
    Vector2   _pad0;
};

struct GPUProbeState
{
    Vector4 offset_state;
};

static uint ddgi_total_probes(Vector3i counts)
{
    return static_cast<uint>(std::max(counts.x, 1) * std::max(counts.y, 1) * std::max(counts.z, 1));
}

static Vector3i ddgi_clamp_counts(Vector3i counts)
{
    return Vector3i(
        std::clamp(counts.x, 2, 32),
        std::clamp(counts.y, 2, 16),
        std::clamp(counts.z, 2, 32));
}

static DDGIUniform build_ddgi_uniform(
    const DDGIPassParams& params,
    Vector3i              probe_counts,
    uint                  rays_per_probe,
    Vector3               origin,
    Vector3i              scroll_offset,
    Vector3i              scroll_delta,
    uint                  frame_index,
    bool                  reset_history)
{
    DDGIUniform u{};
    u.view_proj             = params.view.view_projection;
    u.inv_view_proj         = params.view.inv_view_projection;
    u.camera_pos_max_dist   = Vector4(params.view.camera_position, std::max(params.max_ray_distance, 1.0f));
    u.volume_origin_spacing = Vector4(origin, std::max(params.probe_spacing, 0.1f));
    u.probe_counts_rays     = Vector4i(probe_counts.x, probe_counts.y, probe_counts.z, static_cast<int>(rays_per_probe));
    u.scroll_offset_frame   = Vector4i(scroll_offset.x, scroll_offset.y, scroll_offset.z, static_cast<int>(frame_index));
    u.scroll_delta_count    = Vector4i(scroll_delta.x, scroll_delta.y, scroll_delta.z, static_cast<int>(ddgi_total_probes(probe_counts)));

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

    u.sun_dir_intensity    = Vector4(sun_dir, sun_intensity);
    u.sun_color_hysteresis = Vector4(sun_color, std::clamp(params.hysteresis, 0.0f, 0.99f));
    u.ambient_color_bias   = Vector4(params.scene.ambient_color * params.scene.ambient_intensity, params.normal_bias);
    u.screen_res           = Vector2(
        static_cast<float>(params.view.render_extent.width),
        static_cast<float>(params.view.render_extent.height));
    u.indirect_intensity = params.indirect_intensity;
    u.chebyshev_bias     = params.chebyshev_bias;
    u.irradiance_gamma   = std::max(params.irradiance_gamma, 1.0f);
    u.flags              = (params.enable_relocation ? 1u : 0u) |
                           (params.enable_classify ? 2u : 0u) |
                           (reset_history ? 4u : 0u) |
                           (params.normal_target.valid() ? 8u : 0u);
    return u;
}

bool DDGIPass::init(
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

    // DDGI requires hardware ray tracing (RayQuery + acceleration structures); no fallback.
    if (!device.features.acceleration_structure) {
        return true;
    }

    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/DDGIRayTrace.slang";
        desc.compute_entry = "csmain";
        raytrace_pipeline  = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("ddgi_raytrace")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module                = "sys://Shaders/GI/DDGIRelocateClassify.slang";
        desc.compute_entry         = "csmain";
        relocate_classify_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                         .with_shader_cache(shader_cache)
                                         .with_shader(desc)
                                         .with_label("ddgi_relocate_classify")
                                         .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module                = "sys://Shaders/GI/DDGIUpdateIrradiance.slang";
        desc.compute_entry         = "csmain";
        update_irradiance_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                         .with_shader_cache(shader_cache)
                                         .with_shader(desc)
                                         .with_label("ddgi_update_irradiance")
                                         .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module              = "sys://Shaders/GI/DDGIUpdateDistance.slang";
        desc.compute_entry       = "csmain";
        update_distance_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                       .with_shader_cache(shader_cache)
                                       .with_shader(desc)
                                       .with_label("ddgi_update_distance")
                                       .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/DDGIEvaluate.slang";
        desc.compute_entry = "csmain";
        evaluate_pipeline  = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("ddgi_evaluate")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/DDGIComposite.slang";
        desc.compute_entry = "csmain";
        composite_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("ddgi_composite")
                                 .build();
    }

    GPUSamplerDescriptor sdesc{};
    sdesc.label          = "ddgi_linear_sampler";
    sdesc.min_filter     = GPUFilterMode::LINEAR;
    sdesc.mag_filter     = GPUFilterMode::LINEAR;
    sdesc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
    sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler       = device.create_sampler(sdesc);

    return valid();
}

void DDGIPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    destroy_storage();
    linear_sampler.destroy();
    composite_pipeline.destroy();
    evaluate_pipeline.destroy();
    update_distance_pipeline.destroy();
    update_irradiance_pipeline.destroy();
    relocate_classify_pipeline.destroy();
    raytrace_pipeline.destroy();
}

void DDGIPass::reset_history()
{
    history_initialized = false;
    prev_scroll_offset  = Vector3i(0);
    frame_index         = 0;
}

void DDGIPass::ensure_storage(Vector3i probe_counts, uint rays_per_probe)
{
    if (cached_probe_counts == probe_counts && cached_rays == rays_per_probe &&
        irradiance_atlas.valid() && distance_atlas.valid() &&
        probe_state_buffer.valid() && ray_buffer.valid()) {
        return;
    }

    destroy_storage();

    cached_probe_counts = probe_counts;
    cached_rays         = rays_per_probe;
    history_initialized = false;

    const uint cols        = static_cast<uint>(probe_counts.x * probe_counts.z);
    const uint rows        = static_cast<uint>(probe_counts.y);
    const uint probe_count = ddgi_total_probes(probe_counts);

    {
        GPUTextureDescriptor tdesc{};
        tdesc.label           = "ddgi_irradiance_atlas";
        tdesc.size            = {cols * IRR_TEXELS_PER_PROBE, rows * IRR_TEXELS_PER_PROBE, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
        tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
        tdesc.mip_level_count = 1;
        irradiance_atlas      = device.create_texture(tdesc);
        irradiance_view       = irradiance_atlas.create_view();
    }
    {
        GPUTextureDescriptor tdesc{};
        tdesc.label           = "ddgi_distance_atlas";
        tdesc.size            = {cols * DIST_TEXELS_PER_PROBE, rows * DIST_TEXELS_PER_PROBE, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RG16FLOAT;
        tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
        tdesc.mip_level_count = 1;
        distance_atlas        = device.create_texture(tdesc);
        distance_view         = distance_atlas.create_view();
    }
    {
        const GPUSize64 state_bytes = static_cast<GPUSize64>(probe_count) * sizeof(GPUProbeState);

        GPUBufferDescriptor bdesc{};
        bdesc.label        = "ddgi_probe_states";
        bdesc.size         = state_bytes;
        bdesc.usage        = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        probe_state_buffer = device.create_buffer(bdesc);

        GPUBufferDescriptor sdesc{};
        sdesc.label              = "ddgi_probe_states_staging";
        sdesc.size               = state_bytes;
        sdesc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
        sdesc.mapped_at_creation = true;
        auto staging             = device.create_buffer(sdesc);
        auto mapped              = staging.get_mapped_range();
        if (mapped.data) {
            auto* states = reinterpret_cast<GPUProbeState*>(mapped.data);
            for (uint i = 0; i < probe_count; ++i) {
                states[i].offset_state = Vector4(0.0f, 0.0f, 0.0f, 2.0f); // NEWLY_ALLOCATED
            }
            staging.unmap();
        }

        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.label = "ddgi_probe_states_init";
        auto cmd       = device.create_command_buffer(cmd_desc);
        cmd.copy_buffer_to_buffer(staging, 0, probe_state_buffer, 0, state_bytes);
        cmd.submit();
        device.wait();
        staging.destroy();
    }
    {
        GPUBufferDescriptor bdesc{};
        bdesc.label = "ddgi_ray_buffer";
        bdesc.size  = static_cast<GPUSize64>(probe_count) * static_cast<GPUSize64>(rays_per_probe) * sizeof(Vector4);
        bdesc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        ray_buffer  = device.create_buffer(bdesc);
    }
}

void DDGIPass::destroy_storage()
{
    if (ray_buffer.valid()) {
        ray_buffer.destroy();
    }
    if (probe_state_buffer.valid()) {
        probe_state_buffer.destroy();
    }
    if (distance_view.valid()) {
        distance_view.destroy();
    }
    if (distance_atlas.valid()) {
        distance_atlas.destroy();
    }
    if (irradiance_view.valid()) {
        irradiance_view.destroy();
    }
    if (irradiance_atlas.valid()) {
        irradiance_atlas.destroy();
    }
    cached_probe_counts = Vector3i(0);
    cached_rays         = 0;
    history_initialized = false;
}

DDGIPassData DDGIPass::add(FrameGraphBuilder& builder, const DDGIPassParams& params)
{
    DDGIPassData result{};
    if (!valid() || !params.color_target.valid() || !params.depth_target.valid() ||
        !params.scene.scene_tlas.valid() ||
        params.view.render_extent.width == 0 || params.view.render_extent.height == 0) {
        result.color_output = params.color_target;
        return result;
    }

    const Vector3i probe_counts   = ddgi_clamp_counts(params.probe_counts);
    const uint     rays_per_probe = std::clamp(params.rays_per_probe, 16u, 256u);
    const uint     probe_count    = ddgi_total_probes(probe_counts);
    ensure_storage(probe_counts, rays_per_probe);

    if (!irradiance_atlas.valid() || !distance_atlas.valid() ||
        !probe_state_buffer.valid() || !ray_buffer.valid()) {
        result.color_output = params.color_target;
        return result;
    }

    const float spacing = std::max(params.probe_spacing, 0.1f);
    Vector3     origin  = params.volume_origin;
    Vector3i    scroll_offset(0);
    if (params.follow_camera) {
        Vector3i cam_grid(
            static_cast<int>(std::floor(params.view.camera_position.x / spacing)),
            static_cast<int>(std::floor(params.view.camera_position.y / spacing)),
            static_cast<int>(std::floor(params.view.camera_position.z / spacing)));
        Vector3i min_grid = cam_grid - probe_counts / 2;
        origin            = Vector3(min_grid) * spacing;
        scroll_offset     = min_grid;
    }

    const bool     reset        = !history_initialized;
    const Vector3i scroll_delta = reset ? Vector3i(0) : (scroll_offset - prev_scroll_offset);
    prev_scroll_offset          = scroll_offset;
    history_initialized         = true;

    const uint current_frame = frame_index++;
    const auto uniform_data  = build_ddgi_uniform(
        params,
        probe_counts,
        rays_per_probe,
        origin,
        scroll_offset,
        scroll_delta,
        current_frame,
        reset);

    FrameGraphTexture imported_irr{};
    imported_irr.texture = irradiance_atlas;
    imported_irr.view    = irradiance_view;
    imported_irr.format  = GPUTextureFormat::RGBA16FLOAT;
    imported_irr.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    FrameGraphTexture imported_dist{};
    imported_dist.texture = distance_atlas;
    imported_dist.view    = distance_view;
    imported_dist.format  = GPUTextureFormat::RG16FLOAT;
    imported_dist.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    FrameGraphBuffer imported_states{probe_state_buffer, probe_state_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};
    FrameGraphBuffer imported_rays{ray_buffer, ray_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};

    auto irr_h    = builder.import(imported_irr);
    auto dist_h   = builder.import(imported_dist);
    auto states_h = builder.import(imported_states);
    auto rays_h   = builder.import(imported_rays);

    // Stage 1: Hardware RayQuery probe ray tracing (screen reprojection + multi-bounce DDGI)
    auto trace_data = builder.add_pass<DDGIPassData>(
        "DDGIRayTrace",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input     = pb.sample(params.color_target);
            data.depth_tex       = pb.sample(params.depth_target);
            data.irr_atlas       = pb.sample(irr_h);
            data.dist_atlas      = pb.sample(dist_h);
            data.probe_state_buf = pb.read(states_h);
            data.ray_buf         = pb.write(rays_h);
        },
        [this, params, uniform_data, probe_count, rays_per_probe](
            const DDGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto color_tex = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            auto irr_tex   = resources.get<FrameGraphTexture>(data.irr_atlas);
            auto dist_tex  = resources.get<FrameGraphTexture>(data.dist_atlas);
            if (!color_tex || !depth_tex || !irr_tex || !dist_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 9> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::ACCELERATION_STRUCTURE;
            entries[1].binding = 1;
            entries[1].tlas    = params.scene.scene_tlas;

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(probe_state_buffer, 0, probe_state_buffer.size);

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = irr_tex->view;

            entries[4].type    = GPUResourceType::TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = dist_tex->view;

            entries[5].type    = GPUResourceType::SAMPLER;
            entries[5].binding = 5;
            entries[5].sampler = linear_sampler;

            entries[6].type    = GPUResourceType::TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = color_tex->view;

            entries[7].type    = GPUResourceType::TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = depth_tex->view;

            entries[8].type    = GPUResourceType::BUFFER;
            entries[8].binding = 8;
            entries[8].buffer  = GPUBufferSlice(ray_buffer, 0, ray_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ddgi_raytrace_bg";
            bg_desc.layout  = raytrace_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            const uint total_rays = probe_count * rays_per_probe;
            auto       command    = ctx->cmdlist;
            command.set_pipeline(raytrace_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((total_rays + 63u) / 64u, 1u, 1u);
        });

    // Stage 2: Probe Relocation & Classification (+ toroidal scroll invalidation)
    auto reloc_data = builder.add_pass<DDGIPassData>(
        "DDGIRelocateClassify",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.ray_buf         = pb.read(trace_data.ray_buf);
            data.probe_state_buf = pb.write(trace_data.probe_state_buf);
        },
        [this, uniform_data, probe_count](
            const DDGIPassData& /*data*/, FrameGraphResources& /*resources*/, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 3> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(ray_buffer, 0, ray_buffer.size);

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(probe_state_buffer, 0, probe_state_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ddgi_relocate_classify_bg";
            bg_desc.layout  = relocate_classify_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(relocate_classify_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((probe_count + 63u) / 64u, 1u, 1u);
        });

    // Stage 3: Update Irradiance Atlas (6x6 interior + 1-texel octahedral border)
    auto irr_data = builder.add_pass<DDGIPassData>(
        "DDGIUpdateIrradiance",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.probe_state_buf = pb.read(reloc_data.probe_state_buf);
            data.ray_buf         = pb.read(trace_data.ray_buf);
            data.irr_atlas       = pb.write(trace_data.irr_atlas);
        },
        [this, uniform_data, probe_count](
            const DDGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto irr_tex = resources.get<FrameGraphTexture>(data.irr_atlas);
            if (!irr_tex) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(probe_state_buffer, 0, probe_state_buffer.size);

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(ray_buffer, 0, ray_buffer.size);

            entries[3].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = irr_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ddgi_update_irr_bg";
            bg_desc.layout  = update_irradiance_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(update_irradiance_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(probe_count, 1u, 1u);
        });

    // Stage 4: Update Distance Atlas (14x14 interior + 1-texel octahedral border)
    auto dist_data = builder.add_pass<DDGIPassData>(
        "DDGIUpdateDistance",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.probe_state_buf = pb.read(reloc_data.probe_state_buf);
            data.ray_buf         = pb.read(trace_data.ray_buf);
            data.dist_atlas      = pb.write(trace_data.dist_atlas);
        },
        [this, uniform_data, probe_count](
            const DDGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto dist_tex = resources.get<FrameGraphTexture>(data.dist_atlas);
            if (!dist_tex) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(probe_state_buffer, 0, probe_state_buffer.size);

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(ray_buffer, 0, ray_buffer.size);

            entries[3].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = dist_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ddgi_update_dist_bg";
            bg_desc.layout  = update_distance_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(update_distance_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(probe_count, 1u, 1u);
        });

    // Stage 5: Evaluate screen-space indirect irradiance via Chebyshev visibility
    auto eval_data = builder.add_pass<DDGIPassData>(
        "DDGIEvaluate",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.depth_tex = pb.sample(params.depth_target);
            if (params.normal_target.valid()) {
                data.normal_tex = pb.sample(params.normal_target);
            }
            data.irr_atlas       = pb.sample(irr_data.irr_atlas);
            data.dist_atlas      = pb.sample(dist_data.dist_atlas);
            data.probe_state_buf = pb.read(reloc_data.probe_state_buf);

            GPUTextureDescriptor gdesc{};
            gdesc.label           = "ddgi_irradiance";
            gdesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1};
            gdesc.dimension       = GPUTextureDimension::x2D;
            gdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            gdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            gdesc.mip_level_count = 1;
            data.gi_tex           = pb.create<FrameGraphTexture>(gdesc);
            data.gi_tex           = pb.write(data.gi_tex);
        },
        [this, params, uniform_data](
            const DDGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto depth_tex  = resources.get<FrameGraphTexture>(data.depth_tex);
            auto normal_tex = data.normal_tex.valid() ? resources.get<FrameGraphTexture>(data.normal_tex) : nullptr;
            auto irr_tex    = resources.get<FrameGraphTexture>(data.irr_atlas);
            auto dist_tex   = resources.get<FrameGraphTexture>(data.dist_atlas);
            auto gi_tex     = resources.get<FrameGraphTexture>(data.gi_tex);
            if (!depth_tex || !irr_tex || !dist_tex || !gi_tex) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 8> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = depth_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = irr_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = dist_tex->view;

            entries[4].type    = GPUResourceType::BUFFER;
            entries[4].binding = 4;
            entries[4].buffer  = GPUBufferSlice(probe_state_buffer, 0, probe_state_buffer.size);

            entries[5].type    = GPUResourceType::SAMPLER;
            entries[5].binding = 5;
            entries[5].sampler = linear_sampler;

            entries[6].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = gi_tex->view;

            entries[7].type    = GPUResourceType::TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = normal_tex ? normal_tex->view : irr_tex->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ddgi_evaluate_bg";
            bg_desc.layout  = evaluate_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(evaluate_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(
                (params.view.render_extent.width + 7u) / 8u,
                (params.view.render_extent.height + 7u) / 8u,
                1u);
        });

    // Stage 6: Composite DDGI irradiance onto scene HDR color target
    return builder.add_pass<DDGIPassData>(
        "DDGIComposite",
        [&](DDGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input = pb.sample(params.color_target);
            data.depth_tex   = pb.sample(params.depth_target);
            data.gi_tex      = pb.sample(eval_data.gi_tex);

            GPUTextureDescriptor odesc{};
            odesc.label           = "ddgi_color_out";
            odesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1};
            odesc.dimension       = GPUTextureDimension::x2D;
            odesc.format          = cached_color_format;
            odesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::COPY_SRC;
            odesc.mip_level_count = 1;
            data.color_output     = pb.create<FrameGraphTexture>(odesc);
            data.color_output     = pb.write(data.color_output);
            data.irr_atlas        = eval_data.irr_atlas;
            data.dist_atlas       = eval_data.dist_atlas;
            data.probe_state_buf  = eval_data.probe_state_buf;
            data.ray_buf          = trace_data.ray_buf;
        },
        [this, params, uniform_data](
            const DDGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto in_tex    = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            auto gi_tex    = resources.get<FrameGraphTexture>(data.gi_tex);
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
            bg_desc.label   = "ddgi_composite_bg";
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
