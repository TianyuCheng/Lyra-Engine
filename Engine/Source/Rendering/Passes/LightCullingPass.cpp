#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

using namespace lyra;

bool LightCullingPass::init(const RenderInitContext& ctx)
{
    if (valid()) {
        return true;
    }

    device = ctx.device;

    auto build_entry = [&](CString entry, CString label) -> ComputePipelineBundle {
        PipelineShaderDescriptor shader_desc{};
        shader_desc.module        = "sys://Shaders/Forward/LightCulling.slang";
        shader_desc.compute_entry = entry;

        auto res = ComputePipelineBuilder(device, ctx.compiler, ctx.file_loader)
                       .with_shader_cache(ctx.shader_cache)
                       .with_shader(shader_desc)
                       .with_label(label)
                       .build();
        if (!res) {
            spdlog::error("LightCullingPass({}): {}", entry, res.error());
            return {};
        }
        return std::move(*res);
    };

    clear_pipeline   = build_entry("cs_clear_stats", "light_culling_clear_stats_pipeline");
    count_pipeline   = build_entry("csmain", "light_culling_count_pipeline");
    write_pipeline   = build_entry("cs_write", "light_culling_write_pipeline");
    use_cpu_finalize = (device.backend() == RHIBackend::SOFTGPU);
    if (use_cpu_finalize) {
        finalize_pipeline = build_entry("cs_cpu_finalize", "light_culling_cpu_finalize_pipeline");
    }

    if (!valid()) {
        destroy();
        return false;
    }

    return true;
}

void LightCullingPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    write_pipeline.destroy();
    finalize_pipeline.destroy();
    count_pipeline.destroy();
    clear_pipeline.destroy();
    use_cpu_finalize = false;
    lights_slice     = {};
    device           = {};
}

LightCullingData LightCullingPass::add(
    FrameGraphBuilder&      builder,
    const RenderView&       view,
    const RenderScene&      scene,
    GPUBufferSlice          in_lights_slice,
    const FroxelGridConfig& froxel_config)
{
    LightCullingConfig cfg{};
    cfg.froxel = froxel_config;
    return add(builder, view, scene, in_lights_slice, cfg);
}

LightCullingData LightCullingPass::add(
    FrameGraphBuilder&        builder,
    const RenderView&         view,
    const RenderScene&        scene,
    GPUBufferSlice            in_lights_slice,
    const LightCullingConfig& config)
{
    lights_slice                = in_lights_slice;
    const FroxelGridDesc froxel = FroxelGridDesc::from_view(view, config.froxel);

    const uint total_clusters = froxel.total_froxels();
    uint       local_lights   = static_cast<uint>(scene.local_lights.size());
    if (local_lights == 0u && in_lights_slice.valid() && in_lights_slice.size >= sizeof(GPULightData)) {
        // Defensive upper bound when lights are supplied externally without populating scene.local_lights
        const uint slice_lights = static_cast<uint>(in_lights_slice.size / sizeof(GPULightData));
        if (slice_lights > scene.directional_lights.size()) {
            local_lights = slice_lights - static_cast<uint>(scene.directional_lights.size());
        }
    }

    const uint index_capacity = compute_index_list_capacity(total_clusters, local_lights, config);

    return builder.add_pass<LightCullingData>(
        "LightCullingPass",
        [froxel, total_clusters, index_capacity, mode = config.allocation_mode](LightCullingData& data, FrameGraphPassBuilder& pass_builder) {
            data.froxel              = froxel;
            data.cluster_grid_x      = froxel.grid_x;
            data.cluster_grid_y      = froxel.grid_y;
            data.cluster_grid_z      = froxel.grid_z;
            data.index_list_capacity = index_capacity;
            data.allocation_mode     = mode;

            auto grid_desc           = GPUBufferDescriptor{};
            grid_desc.label          = "cluster_grid_buffer";
            grid_desc.size           = static_cast<GPUSize64>(total_clusters) * 2u * sizeof(uint); // uint2 (offset, count)
            grid_desc.usage          = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::COPY_SRC;
            data.cluster_grid_buffer = pass_builder.create<FrameGraphBuffer>(grid_desc);

            auto index_desc       = GPUBufferDescriptor{};
            index_desc.label      = "cluster_light_index_list";
            index_desc.size       = static_cast<GPUSize64>(index_capacity) * sizeof(uint);
            index_desc.usage      = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::COPY_SRC;
            data.light_index_list = pass_builder.create<FrameGraphBuffer>(index_desc);

            auto stats_desc   = GPUBufferDescriptor{};
            stats_desc.label  = "cluster_light_culling_stats";
            stats_desc.size   = sizeof(LightCullingStats);
            stats_desc.usage  = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::COPY_SRC;
            data.stats_buffer = pass_builder.create<FrameGraphBuffer>(stats_desc);

            data.cluster_grid_buffer = pass_builder.write(data.cluster_grid_buffer);
            data.light_index_list    = pass_builder.write(data.light_index_list);
            data.stats_buffer        = pass_builder.write(data.stats_buffer);
        },
        [this, view, &scene, froxel, config, index_capacity, local_lights](const LightCullingData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena || !valid()) {
                return;
            }

            auto grid_buf  = resources.get<FrameGraphBuffer>(data.cluster_grid_buffer);
            auto index_buf = resources.get<FrameGraphBuffer>(data.light_index_list);
            auto stats_buf = resources.get<FrameGraphBuffer>(data.stats_buffer);
            if (!grid_buf || !index_buf || !stats_buf) {
                return;
            }

            auto active_slice = lights_slice;
            if (!active_slice.valid() && ctx->scene_lighting && ctx->scene_lighting->lights_slice.valid()) {
                active_slice = ctx->scene_lighting->lights_slice;
            }
            if (!active_slice.valid()) {
                SceneLighting sl{};
                sl.init(scene, *ctx->arena, ctx->device);
                active_slice = sl.lights_slice;
            }
            lights_slice = active_slice;

            const uint num_lights = (ctx->scene_lighting)
                                        ? ctx->scene_lighting->total_light_count
                                        : static_cast<uint>(scene.directional_lights.size() + scene.local_lights.size());

            LightCullingUniforms uniforms{};
            uniforms.view_matrix            = view.view;
            uniforms.inv_proj_matrix        = view.inv_projection;
            uniforms.froxel                 = FroxelGridUniforms::from_desc(froxel);
            uniforms.num_lights             = num_lights;
            uniforms.max_lights_per_cluster = std::max(1u, config.max_lights_per_cluster);
            uniforms.max_index_count        = index_capacity;
            uniforms.allocation_mode        = static_cast<uint>(config.allocation_mode);

            const GPUBufferSlice params_slice = ctx->arena->create_uniform(uniforms, 256, ctx->device);

            const uint dispatch_x = (froxel.grid_x + 7u) / 8u;
            const uint dispatch_y = (froxel.grid_y + 7u) / 8u;
            const uint dispatch_z = froxel.grid_z;

            auto command = ctx->cmdlist;

            // 1. Zero-initialize telemetry counters and record index list capacity on GPU
            {
                Array<GPUBindGroupEntry, 2> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = params_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = stats_buf->buffer;
                entries[1].buffer.offset = 0;
                entries[1].buffer.size   = 0;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = clear_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                command.set_pipeline(clear_pipeline);
                command.set_bind_group(0, bg);
                command.dispatch_workgroups(1u, 1u, 1u);

                command.resource_barrier(state_transition(
                    stats_buf->buffer,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            }

            // 2. Pass 1: count & reserve (COMPACT) or direct write (FIXED) + stats accumulation
            {
                Array<GPUBindGroupEntry, 5> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = params_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = stats_buf->buffer;
                entries[1].buffer.offset = 0;
                entries[1].buffer.size   = 0;

                entries[2].type    = GPUResourceType::BUFFER;
                entries[2].binding = 2;
                entries[2].buffer  = active_slice;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = grid_buf->buffer;
                entries[3].buffer.offset = 0;
                entries[3].buffer.size   = 0;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = index_buf->buffer;
                entries[4].buffer.offset = 0;
                entries[4].buffer.size   = 0;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = count_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                command.set_pipeline(count_pipeline);
                command.set_bind_group(0, bg);
                command.dispatch_workgroups(dispatch_x, dispatch_y, dispatch_z);
            }

            // 2b. SoftGPU-only sequential prefix-sum & stats reduction (avoids atomic/group-sync limits on cpp target)
            if (use_cpu_finalize) {
                command.resource_barrier(state_transition(
                    grid_buf->buffer,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

                Array<GPUBindGroupEntry, 3> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = params_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = stats_buf->buffer;
                entries[1].buffer.offset = 0;
                entries[1].buffer.size   = 0;

                entries[2].type          = GPUResourceType::BUFFER;
                entries[2].binding       = 3;
                entries[2].buffer.buffer = grid_buf->buffer;
                entries[2].buffer.offset = 0;
                entries[2].buffer.size   = 0;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = finalize_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                command.set_pipeline(finalize_pipeline);
                command.set_bind_group(0, bg);
                command.dispatch_workgroups(1u, 1u, 1u);
            }

            // 3. Pass 2 (COMPACT only): scatter light indices into each cluster's reserved span
            if (config.allocation_mode == LightCullingAllocationMode::COMPACT && local_lights > 0u && num_lights > 0u) {
                command.resource_barrier(state_transition(
                    grid_buf->buffer,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
                command.resource_barrier(state_transition(
                    stats_buf->buffer,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

                Array<GPUBindGroupEntry, 5> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = params_slice;

                entries[1].type          = GPUResourceType::BUFFER;
                entries[1].binding       = 1;
                entries[1].buffer.buffer = stats_buf->buffer;
                entries[1].buffer.offset = 0;
                entries[1].buffer.size   = 0;

                entries[2].type    = GPUResourceType::BUFFER;
                entries[2].binding = 2;
                entries[2].buffer  = active_slice;

                entries[3].type          = GPUResourceType::BUFFER;
                entries[3].binding       = 3;
                entries[3].buffer.buffer = grid_buf->buffer;
                entries[3].buffer.offset = 0;
                entries[3].buffer.size   = 0;

                entries[4].type          = GPUResourceType::BUFFER;
                entries[4].binding       = 4;
                entries[4].buffer.buffer = index_buf->buffer;
                entries[4].buffer.offset = 0;
                entries[4].buffer.size   = 0;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = write_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                command.set_pipeline(write_pipeline);
                command.set_bind_group(0, bg);
                command.dispatch_workgroups(dispatch_x, dispatch_y, dispatch_z);
            }
        });
}
