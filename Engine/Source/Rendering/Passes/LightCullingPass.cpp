#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

using namespace lyra;
using namespace lyra;

bool LightCullingPass::init(const RenderInitContext& ctx)
{
    if (valid()) {
        return true;
    }

    device = ctx.device;

    // 1. reflect compute layout from sys://Shaders/Forward/LightCulling.slang
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module        = "sys://Shaders/Forward/LightCulling.slang";
    shader_desc.compute_entry = "csmain";

    auto pipeline_res = ComputePipelineBuilder(device, ctx.compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(shader_desc)
                            .with_label("light_culling_pipeline")
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    return valid();
}

void LightCullingPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    pipeline.destroy();
    lights_slice = {};
    device       = {};
}

LightCullingData LightCullingPass::add(
    FrameGraphBuilder&      builder,
    const RenderView&       view,
    const RenderScene&      scene,
    GPUBufferSlice          in_lights_slice,
    const FroxelGridConfig& froxel_config)
{
    lights_slice                        = in_lights_slice;
    const FroxelGridDesc froxel         = FroxelGridDesc::from_view(view, froxel_config);
    const uint           cluster_grid_x = froxel.grid_x;
    const uint           cluster_grid_y = froxel.grid_y;
    const uint           cluster_grid_z = froxel.grid_z;
    const uint           total_clusters = froxel.total_froxels();

    return builder.add_pass<LightCullingData>(
        "LightCullingPass",
        [&, cluster_grid_x, cluster_grid_y, cluster_grid_z, total_clusters](LightCullingData& data, FrameGraphPassBuilder& pass_builder) {
            data.cluster_grid_x = cluster_grid_x;
            data.cluster_grid_y = cluster_grid_y;
            data.cluster_grid_z = cluster_grid_z;

            auto grid_desc           = GPUBufferDescriptor{};
            grid_desc.label          = "cluster_grid_buffer";
            grid_desc.size           = total_clusters * 2 * sizeof(uint); // uint2 (offset, count)
            grid_desc.usage          = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
            data.cluster_grid_buffer = pass_builder.create<FrameGraphBuffer>(grid_desc);

            auto index_desc       = GPUBufferDescriptor{};
            index_desc.label      = "cluster_light_index_list";
            index_desc.size       = total_clusters * 64 * sizeof(uint); // max 64 lights per cluster
            index_desc.usage      = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;
            data.light_index_list = pass_builder.create<FrameGraphBuffer>(index_desc);

            data.cluster_grid_buffer = pass_builder.write(data.cluster_grid_buffer);
            data.light_index_list    = pass_builder.write(data.light_index_list);
        },
        [this, view, &scene, froxel](const LightCullingData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid() || pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            auto grid_buf  = resources.get<FrameGraphBuffer>(data.cluster_grid_buffer);
            auto index_buf = resources.get<FrameGraphBuffer>(data.light_index_list);
            if (!grid_buf || !index_buf) {
                return;
            }

            auto active_slice = lights_slice;
            if (!active_slice.valid() && ctx->scene_lighting && ctx->scene_lighting->lights_slice.valid()) {
                active_slice = ctx->scene_lighting->lights_slice;
            }
            if (!active_slice.valid() && ctx->arena) {
                SceneLighting sl{};
                sl.init(scene, *ctx->arena, ctx->device);
                active_slice = sl.lights_slice;
            }
            lights_slice = active_slice;

            // create bind group
            Array<GPUBindGroupEntry, 3> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = active_slice;

            entries[1].type          = GPUResourceType::BUFFER;
            entries[1].binding       = 1;
            entries[1].buffer.buffer = grid_buf->buffer;
            entries[1].buffer.offset = 0;
            entries[1].buffer.size   = 0;

            entries[2].type          = GPUResourceType::BUFFER;
            entries[2].binding       = 2;
            entries[2].buffer.buffer = index_buf->buffer;
            entries[2].buffer.offset = 0;
            entries[2].buffer.size   = 0;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            LightCullingPushConstants push{};
            push.view_matrix       = view.view;
            push.proj_matrix       = view.projection;
            push.inv_proj_matrix   = view.inv_projection;
            push.screen_resolution = froxel.screen_resolution;
            push.near_plane        = froxel.near_plane;
            push.far_plane         = froxel.far_plane;
            push.cluster_grid_x    = froxel.grid_x;
            push.cluster_grid_y    = froxel.grid_y;
            push.cluster_grid_z    = froxel.grid_z;
            push.num_lights        = (ctx->scene_lighting) ? ctx->scene_lighting->total_light_count : static_cast<uint>(scene.directional_lights.size() + scene.local_lights.size());

            auto command = ctx->cmdlist;
            command.set_pipeline(pipeline);
            command.set_bind_group(0, bg);
            command.set_immediates(0, push);
            command.dispatch_workgroups((froxel.grid_x + 31) / 32, (froxel.grid_y + 31) / 32, froxel.grid_z);
        });
}
