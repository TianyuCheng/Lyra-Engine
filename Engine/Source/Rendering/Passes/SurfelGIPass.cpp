#include <algorithm>
#include <cstring>

#include <Lyra/Rendering/Passes/SurfelGIPass.h>

using namespace lyra;

namespace
{
    /**
     * @brief GPU uniform layout matching `SurfelGIParams` in `sys://Shaders/GI/SurfelGICommon.slang`.
     */
    struct alignas(16) SurfelGIUniform
    {
        Matrix4x4 inv_view_proj       = Matrix4x4(1.0f);
        Matrix4x4 view_proj           = Matrix4x4(1.0f);
        Vector4   camera_pos_max_dist = Vector4(0.0f, 0.0f, 0.0f, 24.0f);
        Vector4   sun_dir_intensity   = Vector4(0.3f, 0.8f, 0.5f, 0.0f);
        Vector4   sun_color_ambient   = Vector4(1.0f, 0.95f, 0.85f, 1.0f);
        Vector4   ambient_color_time  = Vector4(0.0f);
        Vector2   screen_res          = Vector2(1.0f, 1.0f);
        uint      max_surfels         = 32768u;
        float     surfel_radius       = 0.35f;
        float     cell_size           = 0.50f;
        uint      rays_per_surfel     = 8u;
        float     temporal_blend      = 0.90f;
        float     indirect_intensity  = 1.0f;
        uint      proxy_count         = 0u;
        uint      frame_index         = 0u;
        uint      use_ray_tracing     = 1u;
        uint      _pad0               = 0u;
    };

    /**
     * @brief GPU surfel record matching `GPUSurfel` in `sys://Shaders/GI/SurfelGICommon.slang`.
     */
    struct alignas(16) GPUSurfel
    {
        Vector4 pos_radius       = Vector4(0.0f);
        Vector4 normal_frame     = Vector4(0.0f);
        Vector4 irradiance_count = Vector4(0.0f);
        Vector4 albedo_valid     = Vector4(0.0f);
    };

    /**
     * @brief GPU proxy AABB matching `GPUSurfelProxy` in `sys://Shaders/GI/SurfelGICommon.slang`.
     */
    struct alignas(16) GPUSurfelProxy
    {
        Vector4 aabb_min_pad = Vector4(0.0f);
        Vector4 aabb_max_pad = Vector4(0.0f);
        Vector4 albedo_pad   = Vector4(0.5f, 0.5f, 0.5f, 0.0f);
        Vector4 emissive_pad = Vector4(0.0f);
    };

    struct ClearHashPushConstants
    {
        uint clear_counters = 0u;
        uint _pad0          = 0u;
        uint _pad1          = 0u;
        uint _pad2          = 0u;
    };

    SurfelGIUniform build_uniform(
        const SurfelGIPassParams& params,
        uint                      max_surfels,
        uint                      proxy_count,
        uint                      frame_index)
    {
        SurfelGIUniform u{};
        u.view_proj           = params.view.view_projection;
        u.inv_view_proj       = params.view.inv_view_projection;
        u.camera_pos_max_dist = Vector4(params.view.camera_position, std::clamp(params.max_ray_distance, 2.0f, 128.0f));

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

        u.sun_dir_intensity  = Vector4(sun_dir, sun_intensity);
        u.sun_color_ambient  = Vector4(sun_color, params.scene.ambient_intensity);
        u.ambient_color_time = Vector4(params.scene.ambient_color, params.time);
        u.screen_res         = Vector2(
            static_cast<float>(std::max(1u, params.view.render_extent.width)),
            static_cast<float>(std::max(1u, params.view.render_extent.height)));
        u.max_surfels        = max_surfels;
        u.surfel_radius      = std::clamp(params.surfel_radius, 0.05f, 2.0f);
        u.cell_size          = std::clamp(params.cell_size, 0.1f, 4.0f);
        u.rays_per_surfel    = std::clamp(params.rays_per_surfel, 1u, 64u);
        u.temporal_blend     = std::clamp(params.temporal_blend, 0.0f, 0.98f);
        u.indirect_intensity = std::max(0.0f, params.indirect_intensity);
        u.proxy_count        = proxy_count;
        u.frame_index        = frame_index;
        u.use_ray_tracing    = params.use_ray_tracing ? 1u : 0u;
        u._pad0              = params.normal_target.valid() ? 1u : 0u;
        return u;
    }
} // namespace

bool SurfelGIPass::init(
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

    // Surfel GI requires hardware ray tracing (RayQuery + acceleration structures); no fallback.
    if (!device.features.acceleration_structure) {
        return true;
    }

    {
        PipelineShaderDescriptor desc{};
        desc.module         = "sys://Shaders/GI/SurfelClearHash.slang";
        desc.compute_entry  = "csmain";
        clear_hash_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                  .with_shader_cache(shader_cache)
                                  .with_shader(desc)
                                  .with_label("surfel_gi_clear_hash")
                                  .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module          = "sys://Shaders/GI/SurfelHashInsert.slang";
        desc.compute_entry   = "csmain";
        hash_insert_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                   .with_shader_cache(shader_cache)
                                   .with_shader(desc)
                                   .with_label("surfel_gi_hash_insert")
                                   .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/SurfelSpawn.slang";
        desc.compute_entry = "csmain";
        spawn_pipeline     = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("surfel_gi_spawn")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/SurfelUpdate.slang";
        desc.compute_entry = "csmain";
        update_pipeline    = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("surfel_gi_update")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/SurfelEvaluate.slang";
        desc.compute_entry = "csmain";
        evaluate_pipeline  = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("surfel_gi_evaluate")
                                 .build();
    }
    {
        PipelineShaderDescriptor desc{};
        desc.module        = "sys://Shaders/GI/SurfelComposite.slang";
        desc.compute_entry = "csmain";
        composite_pipeline = ComputePipelineBuilder(device, compiler, file_loader)
                                 .with_shader_cache(shader_cache)
                                 .with_shader(desc)
                                 .with_label("surfel_gi_composite")
                                 .build();
    }

    GPUSamplerDescriptor sdesc{};
    sdesc.label          = "surfel_gi_linear_sampler";
    sdesc.min_filter     = GPUFilterMode::LINEAR;
    sdesc.mag_filter     = GPUFilterMode::LINEAR;
    sdesc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
    sdesc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    sdesc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler       = device.create_sampler(sdesc);

    return valid();
}

void SurfelGIPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    destroy_storage();
    linear_sampler.destroy();
    composite_pipeline.destroy();
    evaluate_pipeline.destroy();
    update_pipeline.destroy();
    spawn_pipeline.destroy();
    hash_insert_pipeline.destroy();
    clear_hash_pipeline.destroy();
}

void SurfelGIPass::reset_history()
{
    frame_index      = 0u;
    hash_initialized = false;
}

void SurfelGIPass::destroy_storage()
{
    if (occlusion_view.valid()) {
        occlusion_view.destroy();
    }
    if (occlusion_texture.valid()) {
        occlusion_texture.destroy();
    }
    hash_buffer.destroy();
    free_list_buffer.destroy();
    counter_buffer.destroy();
    surfel_buffer.destroy();
    cached_max_surfels = 0u;
    hash_initialized   = false;
}

void SurfelGIPass::ensure_storage(uint max_surfels)
{
    if (cached_max_surfels == max_surfels && surfel_buffer.valid() &&
        counter_buffer.valid() && hash_buffer.valid() && free_list_buffer.valid() &&
        occlusion_texture.valid() && occlusion_view.valid()) {
        return;
    }

    destroy_storage();
    cached_max_surfels = max_surfels;

    {
        GPUBufferDescriptor desc{};
        desc.label = "surfel_gi_surfels";
        desc.size  = static_cast<GPUSize64>(max_surfels) * sizeof(GPUSurfel);
        desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        surfel_buffer = device.create_buffer(desc);
    }
    {
        GPUBufferDescriptor desc{};
        desc.label = "surfel_gi_counters";
        desc.size  = 4u * sizeof(uint);
        desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        counter_buffer = device.create_buffer(desc);
    }
    {
        GPUBufferDescriptor desc{};
        desc.label = "surfel_gi_free_list";
        desc.size  = static_cast<GPUSize64>(max_surfels) * sizeof(uint);
        desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        free_list_buffer = device.create_buffer(desc);
    }
    {
        GPUBufferDescriptor desc{};
        desc.label = "surfel_gi_hash_table";
        desc.size  = static_cast<GPUSize64>(HASH_BUCKETS) * BUCKET_SLOTS * sizeof(uint);
        desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
        hash_buffer = device.create_buffer(desc);
    }
    {
        const uint rows = (max_surfels + OCCLUSION_ATLAS_COLS - 1u) / OCCLUSION_ATLAS_COLS;
        GPUTextureDescriptor tdesc{};
        tdesc.label           = "surfel_gi_occlusion_atlas";
        tdesc.size            = {OCCLUSION_ATLAS_COLS * OCCLUSION_TEXELS_PER_SURFEL, rows * OCCLUSION_TEXELS_PER_SURFEL, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RG16FLOAT;
        tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
        tdesc.mip_level_count = 1;
        occlusion_texture     = device.create_texture(tdesc);
        occlusion_view        = occlusion_texture.create_view();
    }
    hash_initialized = false;
}

SurfelGIPassData SurfelGIPass::add(FrameGraphBuilder& builder, const SurfelGIPassParams& params)
{
    SurfelGIPassData result{};
    if (!valid() || !params.color_target.valid() || !params.depth_target.valid() ||
        !params.scene.scene_tlas.valid() ||
        params.view.render_extent.width == 0 || params.view.render_extent.height == 0) {
        result.color_output = params.color_target;
        return result;
    }

    const uint max_surfels = std::clamp(params.max_surfels, 4096u, 131072u);
    ensure_storage(max_surfels);

    if (!surfel_buffer.valid() || !counter_buffer.valid() || !hash_buffer.valid() ||
        !free_list_buffer.valid() || !occlusion_texture.valid() || !occlusion_view.valid()) {
        result.color_output = params.color_target;
        return result;
    }

    FrameGraphBuffer  imported_surfels{surfel_buffer, surfel_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};
    FrameGraphBuffer  imported_counters{counter_buffer, counter_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};
    FrameGraphBuffer  imported_hash{hash_buffer, hash_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};
    FrameGraphBuffer  imported_free{free_list_buffer, free_list_buffer.size, shader_resource_buffer_state(GPUBarrierSync::COMPUTE)};
    FrameGraphTexture imported_occ{};
    imported_occ.texture = occlusion_texture;
    imported_occ.view    = occlusion_view;
    imported_occ.format  = GPUTextureFormat::RG16FLOAT;
    imported_occ.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    auto surfel_h  = builder.import(imported_surfels);
    auto counter_h = builder.import(imported_counters);
    auto hash_h    = builder.import(imported_hash);
    auto free_h    = builder.import(imported_free);
    auto occ_h     = builder.import(imported_occ);

    const uint current_frame = frame_index++;
    const uint proxy_count   = static_cast<uint>(std::min<usize>(params.scene.meshes.size(), 512));
    const auto uniform_data  = build_uniform(params, max_surfels, proxy_count, current_frame);
    const bool need_init     = !hash_initialized;
    hash_initialized         = true;

    // Optional Stage 0: Initialize hash & surfel counter on first frame / reset
    if (need_init) {
        auto init_data = builder.add_pass<SurfelGIPassData>(
            "SurfelGIInit",
            [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
                data.hash_buf    = pb.write(hash_h);
                data.counter_buf = pb.write(counter_h);
            },
            [this](const SurfelGIPassData& /*data*/, FrameGraphResources& /*resources*/, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) {
                    return;
                }
                Array<GPUBindGroupEntry, 2> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

                entries[1].type    = GPUResourceType::BUFFER;
                entries[1].binding = 1;
                entries[1].buffer  = GPUBufferSlice(counter_buffer, 0, counter_buffer.size);

                GPUBindGroupDescriptor bg_desc{};
                bg_desc.label   = "surfel_gi_init_bg";
                bg_desc.layout  = clear_hash_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                ClearHashPushConstants push{};
                push.clear_counters = 1u;

                const uint total = HASH_BUCKETS * BUCKET_SLOTS;
                auto command     = ctx->cmdlist;
                command.set_pipeline(clear_hash_pipeline);
                command.set_bind_group(0, bg);
                command.set_immediates(0, push);
                command.dispatch_workgroups((total + 63u) / 64u, 1u, 1u);
            });
        hash_h    = init_data.hash_buf;
        counter_h = init_data.counter_buf;
    }

    // Stage 1: Adaptive tile-based surfel spawning using previous frame's spatial hash
    auto spawn_data = builder.add_pass<SurfelGIPassData>(
        "SurfelGISpawn",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input   = pb.sample(params.color_target);
            data.depth_tex     = pb.sample(params.depth_target);
            data.hash_buf      = pb.read(hash_h);
            data.surfel_buf    = pb.write(surfel_h);
            data.counter_buf   = pb.write(counter_h);
            data.free_list_buf = pb.read(free_h);
        },
        [this, params, uniform_data](const SurfelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto color_tex = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            if (!color_tex || !depth_tex) {
                return;
            }

            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 7> entries{};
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
            entries[3].buffer  = GPUBufferSlice(surfel_buffer, 0, surfel_buffer.size);

            entries[4].type    = GPUResourceType::BUFFER;
            entries[4].binding = 4;
            entries[4].buffer  = GPUBufferSlice(counter_buffer, 0, counter_buffer.size);

            entries[5].type    = GPUResourceType::BUFFER;
            entries[5].binding = 5;
            entries[5].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

            entries[6].type    = GPUResourceType::BUFFER;
            entries[6].binding = 6;
            entries[6].buffer  = GPUBufferSlice(free_list_buffer, 0, free_list_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "surfel_gi_spawn_bg";
            bg_desc.layout  = spawn_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            const uint tiles_x = (params.view.render_extent.width + 7u) / 8u;
            const uint tiles_y = (params.view.render_extent.height + 7u) / 8u;

            auto command = ctx->cmdlist;
            command.set_pipeline(spawn_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((tiles_x + 7u) / 8u, (tiles_y + 7u) / 8u, 1u);
        });

    // Stage 2: Clear spatial hash table
    auto clear_data = builder.add_pass<SurfelGIPassData>(
        "SurfelGIClearHash",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.hash_buf = pb.write(spawn_data.hash_buf);
        },
        [this](const SurfelGIPassData& /*data*/, FrameGraphResources& /*resources*/, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            Array<GPUBindGroupEntry, 2> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(counter_buffer, 0, counter_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "surfel_gi_clear_hash_bg";
            bg_desc.layout  = clear_hash_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            ClearHashPushConstants push{};
            push.clear_counters = 0u;

            const uint total = HASH_BUCKETS * BUCKET_SLOTS;
            auto command     = ctx->cmdlist;
            command.set_pipeline(clear_hash_pipeline);
            command.set_bind_group(0, bg);
            command.set_immediates(0, push);
            command.dispatch_workgroups((total + 63u) / 64u, 1u, 1u);
        });

    // Stage 3: Insert all active surfels (including newly spawned ones) into spatial hash
    auto insert_data = builder.add_pass<SurfelGIPassData>(
        "SurfelGIHashInsert",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.surfel_buf  = pb.read(spawn_data.surfel_buf);
            data.counter_buf = pb.read(spawn_data.counter_buf);
            data.hash_buf    = pb.write(clear_data.hash_buf);
        },
        [this, uniform_data, max_surfels](const SurfelGIPassData& /*data*/, FrameGraphResources& /*resources*/, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto u_slice = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 4> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = u_slice;

            entries[1].type    = GPUResourceType::BUFFER;
            entries[1].binding = 1;
            entries[1].buffer  = GPUBufferSlice(surfel_buffer, 0, surfel_buffer.size);

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(counter_buffer, 0, counter_buffer.size);

            entries[3].type    = GPUResourceType::BUFFER;
            entries[3].binding = 3;
            entries[3].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "surfel_gi_hash_insert_bg";
            bg_desc.layout  = hash_insert_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(hash_insert_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((max_surfels + 63u) / 64u, 1u, 1u);
        });

    // Stage 4: Update surfel irradiance via hardware RayQuery against scene_tlas & temporal filtering
    auto update_data = builder.add_pass<SurfelGIPassData>(
        "SurfelGIUpdate",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input     = pb.sample(params.color_target);
            data.depth_tex       = pb.sample(params.depth_target);
            data.counter_buf     = pb.write(insert_data.counter_buf);
            data.hash_buf        = pb.read(insert_data.hash_buf);
            data.surfel_buf      = pb.write(insert_data.surfel_buf);
            data.occlusion_atlas = pb.write(occ_h);
            data.free_list_buf   = pb.write(spawn_data.free_list_buf);
        },
        [this, params, uniform_data, max_surfels](const SurfelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto color_tex = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_tex);
            auto occ_tex   = resources.get<FrameGraphTexture>(data.occlusion_atlas);
            if (!color_tex || !depth_tex || !occ_tex) {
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
            entries[2].buffer  = GPUBufferSlice(surfel_buffer, 0, surfel_buffer.size);

            entries[3].type    = GPUResourceType::BUFFER;
            entries[3].binding = 3;
            entries[3].buffer  = GPUBufferSlice(counter_buffer, 0, counter_buffer.size);

            entries[4].type    = GPUResourceType::BUFFER;
            entries[4].binding = 4;
            entries[4].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

            entries[5].type    = GPUResourceType::TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = color_tex->view;

            entries[6].type    = GPUResourceType::TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = depth_tex->view;

            entries[7].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = occ_tex->view;

            entries[8].type    = GPUResourceType::BUFFER;
            entries[8].binding = 8;
            entries[8].buffer  = GPUBufferSlice(free_list_buffer, 0, free_list_buffer.size);

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "surfel_gi_update_bg";
            bg_desc.layout  = update_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(update_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups((max_surfels + 63u) / 64u, 1u, 1u);
        });

    // Stage 5: Evaluate indirect irradiance from world-space surfels
    auto eval_data = builder.add_pass<SurfelGIPassData>(
        "SurfelGIEvaluate",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.depth_tex  = pb.sample(params.depth_target);
            if (params.normal_target.valid()) {
                data.normal_tex = pb.sample(params.normal_target);
            }
            data.occlusion_atlas = pb.sample(update_data.occlusion_atlas);
            data.surfel_buf      = pb.read(update_data.surfel_buf);
            data.hash_buf        = pb.read(update_data.hash_buf);

            GPUTextureDescriptor gdesc{};
            gdesc.label           = "surfel_gi_irradiance";
            gdesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1};
            gdesc.dimension       = GPUTextureDimension::x2D;
            gdesc.format          = GPUTextureFormat::RGBA16FLOAT;
            gdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            gdesc.mip_level_count = 1;
            data.gi_tex           = pb.create<FrameGraphTexture>(gdesc);
            data.gi_tex           = pb.write(data.gi_tex);
        },
        [this, params, uniform_data](const SurfelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto depth_tex  = resources.get<FrameGraphTexture>(data.depth_tex);
            auto normal_tex = data.normal_tex.valid() ? resources.get<FrameGraphTexture>(data.normal_tex) : nullptr;
            auto occ_tex    = resources.get<FrameGraphTexture>(data.occlusion_atlas);
            auto gi_tex     = resources.get<FrameGraphTexture>(data.gi_tex);
            if (!depth_tex || !occ_tex || !gi_tex) {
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

            entries[2].type    = GPUResourceType::BUFFER;
            entries[2].binding = 2;
            entries[2].buffer  = GPUBufferSlice(surfel_buffer, 0, surfel_buffer.size);

            entries[3].type    = GPUResourceType::BUFFER;
            entries[3].binding = 3;
            entries[3].buffer  = GPUBufferSlice(hash_buffer, 0, hash_buffer.size);

            entries[4].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = gi_tex->view;

            entries[5].type    = GPUResourceType::TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = normal_tex ? normal_tex->view : depth_tex->view;

            entries[6].type    = GPUResourceType::TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = occ_tex->view;

            entries[7].type    = GPUResourceType::SAMPLER;
            entries[7].binding = 7;
            entries[7].sampler = linear_sampler;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "surfel_gi_evaluate_bg";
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

    // Stage 6: Composite Surfel GI onto scene color target
    return builder.add_pass<SurfelGIPassData>(
        "SurfelGIComposite",
        [&](SurfelGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input = pb.sample(params.color_target);
            data.depth_tex   = pb.sample(params.depth_target);
            data.gi_tex      = pb.sample(eval_data.gi_tex);

            GPUTextureDescriptor odesc{};
            odesc.label           = "surfel_gi_color_out";
            odesc.size            = {params.view.render_extent.width, params.view.render_extent.height, 1};
            odesc.dimension       = GPUTextureDimension::x2D;
            odesc.format          = cached_color_format;
            odesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::COPY_SRC;
            odesc.mip_level_count = 1;
            data.color_output     = pb.create<FrameGraphTexture>(odesc);
            data.color_output     = pb.write(data.color_output);
            data.surfel_buf       = eval_data.surfel_buf;
            data.counter_buf      = update_data.counter_buf;
            data.hash_buf         = eval_data.hash_buf;
        },
        [this, params, uniform_data](const SurfelGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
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
            bg_desc.label   = "surfel_gi_composite_bg";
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
