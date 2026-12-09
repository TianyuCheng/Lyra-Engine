#include <Lyra/Assets.hpp>
#include <Lyra/Graphics.hpp>

#include <Lyra/Rendering/Passes/GPUDrivenTypes.h>
#include <Lyra/Rendering/Passes/GPUDrivenResources.h>

using namespace lyra;

static void destroy_buffer_if_valid(GPUBuffer& buf)
{
    if (buf.valid()) {
        buf.destroy();
        buf = {};
    }
}

static uint compute_grown_capacity(uint current, uint target)
{
    return current == 0 ? target : std::max(current * 2, target);
}

GPUBuffer GPUDrivenResources::make_storage_buffer(GPUDevice device, usize size, CString label) const
{
    auto bdesc  = GPUBufferDescriptor{};
    bdesc.label = label;
    bdesc.size  = size;
    bdesc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::INDIRECT | GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_WRITE;
    return device.create_buffer(bdesc);
}

void GPUDrivenResources::create_point_sampler(GPUDevice device)
{
    auto smp_desc           = GPUSamplerDescriptor{};
    smp_desc.label          = "hiz_point_sampler";
    smp_desc.min_filter     = GPUFilterMode::NEAREST;
    smp_desc.mag_filter     = GPUFilterMode::NEAREST;
    smp_desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
    smp_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    smp_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    smp_desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
    point_sampler           = device.create_sampler(smp_desc);
}

void GPUDrivenResources::create_default_hiz_texture(GPUDevice device)
{
    auto def_tex_desc   = GPUTextureDescriptor{};
    def_tex_desc.label  = "default_hiz_fallback";
    def_tex_desc.size   = {1, 1, 1};
    def_tex_desc.format = GPUTextureFormat::R32FLOAT;
    def_tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
    default_hiz_texture = device.create_texture(def_tex_desc);
    default_hiz_view    = default_hiz_texture.create_view();

    // Initialize default Hi-Z to 1.0f (furthest depth for standard Z)
    float far_depth                 = 1.0f;
    auto  staging_desc              = GPUBufferDescriptor{};
    staging_desc.size               = sizeof(float);
    staging_desc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
    staging_desc.mapped_at_creation = true;
    auto staging_buf                = device.create_buffer(staging_desc);
    auto mapped                     = staging_buf.get_mapped_range<float>();
    *mapped.data                    = far_depth;
    staging_buf.unmap();

    auto cmd_desc  = GPUCommandBufferDescriptor{};
    cmd_desc.label = "gpudriven_default_hiz_init_cmd";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);

    GPUTexelCopyBufferInfo src_info{};
    src_info.buffer         = staging_buf;
    src_info.bytes_per_row  = 4;
    src_info.rows_per_image = 1;
    GPUTexelCopyTextureInfo dst_info{};
    dst_info.texture = default_hiz_texture;
    dst_info.aspect  = GPUTextureAspect::COLOR;

    cmdbuf.resource_barrier(state_transition(default_hiz_texture, undefined_texture_state(), copy_dst_texture_state()));
    cmdbuf.copy_buffer_to_texture(src_info, dst_info, {1, 1, 1});
    cmdbuf.resource_barrier(state_transition(default_hiz_texture, copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
    cmdbuf.submit();
    device.wait();
    staging_buf.destroy();
}

bool GPUDrivenResources::init(GPUDevice device, const GPUDrivenSettings& settings)
{
    create_point_sampler(device);
    create_default_hiz_texture(device);

    camera_buffer            = make_storage_buffer(device, sizeof(GPUCameraData), "gpudriven_camera_uniforms");
    dummy_storage_buffer     = make_storage_buffer(device, 64, "gpudriven_dummy_storage");
    vis_dispatch_args_buffer = make_storage_buffer(device, sizeof(GPUDispatchIndirectCommand) * 32, "gpudriven_vis_dispatch_args");

    {
        auto smp_desc           = GPUSamplerDescriptor{};
        smp_desc.label          = "gpudriven_linear_sampler";
        smp_desc.min_filter     = GPUFilterMode::LINEAR;
        smp_desc.mag_filter     = GPUFilterMode::LINEAR;
        smp_desc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
        smp_desc.address_mode_u = GPUAddressMode::REPEAT;
        smp_desc.address_mode_v = GPUAddressMode::REPEAT;
        smp_desc.address_mode_w = GPUAddressMode::REPEAT;
        linear_sampler          = device.create_sampler(smp_desc);

        auto wtex_desc        = GPUTextureDescriptor{};
        wtex_desc.label       = "gpudriven_default_white";
        wtex_desc.size        = {1, 1, 1};
        wtex_desc.format      = GPUTextureFormat::RGBA8UNORM;
        wtex_desc.usage       = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        default_white_texture = device.create_texture(wtex_desc);
        if (default_white_texture.valid()) {
            default_white_view = default_white_texture.create_view();
        }

        GPUResourceTableDescriptor table_desc{};
        table_desc.label       = "gpudriven_material_texture_table";
        table_desc.size        = 128;
        material_texture_table = device.create_resource_table(table_desc);
        if (material_texture_table.valid() && default_white_view.valid() && linear_sampler.valid()) {
            Array<GPUResourceTableEntry, 2> entries{};
            entries[0].index   = 0;
            entries[0].type    = GPUResourceType::TEXTURE;
            entries[0].texture = default_white_view.handle;
            entries[1].index   = 1;
            entries[1].type    = GPUResourceType::SAMPLER;
            entries[1].sampler = linear_sampler.handle;
            material_texture_table.update(entries);
        }
    }

    ensure_capacities(device, settings, settings.max_instances, settings.max_meshlets, settings.max_mesh_task_batches);
    return true;
}

void GPUDrivenResources::destroy()
{
    destroy_buffer_if_valid(camera_buffer);
    destroy_buffer_if_valid(instance_buffer);
    destroy_buffer_if_valid(indirect_draw_buffer_phase1);
    destroy_buffer_if_valid(indirect_draw_buffer_phase2);
    destroy_buffer_if_valid(meshlet_desc_buffer);
    destroy_buffer_if_valid(mesh_draw_commands_phase1);
    destroy_buffer_if_valid(mesh_draw_commands_phase2);
    destroy_buffer_if_valid(visibility_history_buffer);
    destroy_buffer_if_valid(visible_meshlets_phase1);
    destroy_buffer_if_valid(visible_meshlets_phase2);
    destroy_buffer_if_valid(readback_draw_p1);
    destroy_buffer_if_valid(readback_draw_p2);
    destroy_buffer_if_valid(material_buffer);
    destroy_buffer_if_valid(dummy_storage_buffer);
    destroy_buffer_if_valid(vis_dispatch_args_buffer);
    destroy_buffer_if_valid(vis_tile_coords_buffer);
    destroy_buffer_if_valid(vis_tile_flags_buffer);
    destroy_buffer_if_valid(vis_tile_offsets_buffer);

    reset_hiz_history();

    for (auto& staged : retired_staging) {
        if (staged.buffer.valid()) {
            staged.buffer.destroy();
        }
    }
    retired_staging.clear();

    if (material_texture_table.valid()) {
        material_texture_table.destroy();
        material_texture_table = {};
    }
    if (default_white_view.valid()) {
        default_white_view.destroy();
        default_white_view = {};
    }
    if (default_white_texture.valid()) {
        default_white_texture.destroy();
        default_white_texture = {};
    }
    if (linear_sampler.valid()) {
        linear_sampler.destroy();
        linear_sampler = {};
    }
    if (default_hiz_view.valid()) {
        default_hiz_view.destroy();
        default_hiz_view = {};
    }
    if (default_hiz_texture.valid()) {
        default_hiz_texture.destroy();
        default_hiz_texture = {};
    }
    if (point_sampler.valid()) {
        point_sampler.destroy();
        point_sampler = {};
    }

    current_instance_capacity  = 0;
    current_meshlet_capacity   = 0;
    current_mesh_task_capacity = 0;
    current_vis_tile_capacity  = 0;
    pending_readback_draws     = 0;
    pending_readback_two_phase = false;
}

void GPUDrivenResources::reset_hiz_history()
{
    if (hiz_history_view.valid()) {
        hiz_history_view.destroy();
        hiz_history_view = {};
    }
    if (hiz_history_texture.valid()) {
        hiz_history_texture.destroy();
        hiz_history_texture = {};
    }
    hiz_history_extent = {0, 0};
}

void GPUDrivenResources::ensure_hiz_history(GPUDevice device, GPUExtent2D depth_extent)
{
    uint width  = std::max(1u, depth_extent.width / 2);
    uint height = std::max(1u, depth_extent.height / 2);
    if (hiz_history_texture.valid() && hiz_history_extent.width == width && hiz_history_extent.height == height) {
        return;
    }

    reset_hiz_history();

    uint mips = static_cast<uint>(std::floor(std::log2(std::max(width, height)))) + 1;

    auto desc            = GPUTextureDescriptor{};
    desc.label           = "gpudriven_hiz_history";
    desc.size            = {width, height, 1};
    desc.dimension       = GPUTextureDimension::x2D;
    desc.format          = GPUTextureFormat::R32FLOAT;
    desc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
    desc.mip_level_count = mips;
    hiz_history_texture  = device.create_texture(desc);
    hiz_history_view     = hiz_history_texture.create_view();
    hiz_history_extent   = {width, height};
}

GPUTextureViewHandle GPUDrivenResources::active_hiz_view() const
{
    return hiz_history_view.valid() ? hiz_history_view.handle : default_hiz_view.handle;
}

void GPUDrivenResources::upload_buffer(
    GPUDevice          device,
    GPUCommandEncoder& cmd,
    const GPUBuffer&   dst,
    const void*        data,
    usize              size)
{
    if (!dst.valid() || !data || size == 0) {
        return;
    }

    auto sdesc               = GPUBufferDescriptor{};
    sdesc.label              = "gpudriven_staging_upload";
    sdesc.size               = size;
    sdesc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
    sdesc.mapped_at_creation = true;
    auto staging             = device.create_buffer(sdesc);
    if (!staging.valid()) {
        return;
    }

    auto mapped = staging.get_mapped_range();
    if (mapped.data) {
        std::memcpy(mapped.data, data, size);
    }
    staging.unmap();

    cmd.resource_barrier(state_transition(dst.handle, undefined_buffer_state(), copy_dst_buffer_state()));
    cmd.copy_buffer_to_buffer(staging, 0, dst, 0, size);
    cmd.resource_barrier(state_transition(dst.handle, copy_dst_buffer_state(), unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

    retired_staging.push_back(RetiredStagingBuffer{staging, 2});
}

void GPUDrivenResources::flush_retired_staging()
{
    for (usize i = 0; i < retired_staging.size();) {
        if (retired_staging[i].frames_remaining == 0) {
            if (retired_staging[i].buffer.valid()) {
                retired_staging[i].buffer.destroy();
            }
            retired_staging.erase(retired_staging.begin() + i);
        } else {
            retired_staging[i].frames_remaining--;
            ++i;
        }
    }
}

void GPUDrivenResources::read_telemetry(uint& out_phase1_culled, uint& out_phase2_revealed)
{
    if (pending_readback_draws == 0 || !readback_draw_p1.valid()) {
        return;
    }

    const GPUSize64 bytes = static_cast<GPUSize64>(pending_readback_draws) * sizeof(GPUDrawIndexedIndirectCommand);

    uint culled_p1 = 0;
    readback_draw_p1.map(GPUMapMode::READ, 0, bytes);
    auto p1_range = readback_draw_p1.get_mapped_range<GPUDrawIndexedIndirectCommand>();
    if (p1_range.data) {
        for (uint i = 0; i < pending_readback_draws && i < p1_range.count; ++i) {
            if (p1_range.data[i].instance_count == 0) {
                ++culled_p1;
            }
        }
    }
    readback_draw_p1.unmap();
    out_phase1_culled = culled_p1;

    uint revealed_p2 = 0;
    if (pending_readback_two_phase && readback_draw_p2.valid()) {
        readback_draw_p2.map(GPUMapMode::READ, 0, bytes);
        auto p2_range = readback_draw_p2.get_mapped_range<GPUDrawIndexedIndirectCommand>();
        if (p2_range.data) {
            for (uint i = 0; i < pending_readback_draws && i < p2_range.count; ++i) {
                if (p2_range.data[i].instance_count > 0) {
                    ++revealed_p2;
                }
            }
        }
        readback_draw_p2.unmap();
    }
    out_phase2_revealed    = revealed_p2;
    pending_readback_draws = 0;
}

void GPUDrivenResources::record_telemetry_copy(GPUCommandEncoder& cmd, uint num_draws, bool two_phase_enabled)
{
    if (num_draws == 0 || !readback_draw_p1.valid() || !indirect_draw_buffer_phase1.valid()) {
        pending_readback_draws = 0;
        return;
    }

    const GPUSize64 bytes = static_cast<GPUSize64>(num_draws) * sizeof(GPUDrawIndexedIndirectCommand);

    cmd.resource_barrier(state_transition(indirect_draw_buffer_phase1.handle, indirect_argument_state(), copy_src_buffer_state()));
    cmd.copy_buffer_to_buffer(indirect_draw_buffer_phase1, 0, readback_draw_p1, 0, bytes);
    cmd.resource_barrier(state_transition(indirect_draw_buffer_phase1.handle, copy_src_buffer_state(), indirect_argument_state()));

    if (two_phase_enabled && readback_draw_p2.valid() && indirect_draw_buffer_phase2.valid()) {
        cmd.resource_barrier(state_transition(indirect_draw_buffer_phase2.handle, indirect_argument_state(), copy_src_buffer_state()));
        cmd.copy_buffer_to_buffer(indirect_draw_buffer_phase2, 0, readback_draw_p2, 0, bytes);
        cmd.resource_barrier(state_transition(indirect_draw_buffer_phase2.handle, copy_src_buffer_state(), indirect_argument_state()));
    }

    pending_readback_draws     = num_draws;
    pending_readback_two_phase = two_phase_enabled;
}

void GPUDrivenResources::ensure_capacities(
    GPUDevice                device,
    const GPUDrivenSettings& settings,
    uint                     required_instances,
    uint                     required_meshlets,
    uint                     required_mesh_tasks)
{
    uint target_instances = std::max(settings.max_instances, required_instances);
    if (target_instances > current_instance_capacity) {
        uint new_capacity = compute_grown_capacity(current_instance_capacity, target_instances);

        destroy_buffer_if_valid(instance_buffer);
        destroy_buffer_if_valid(indirect_draw_buffer_phase1);
        destroy_buffer_if_valid(indirect_draw_buffer_phase2);
        destroy_buffer_if_valid(readback_draw_p1);
        destroy_buffer_if_valid(readback_draw_p2);
        destroy_buffer_if_valid(material_buffer);

        instance_buffer             = make_storage_buffer(device, sizeof(GPUDrivenInstanceData) * new_capacity, "gpudriven_instances");
        indirect_draw_buffer_phase1 = make_storage_buffer(device, sizeof(GPUDrawIndexedIndirectCommand) * new_capacity, "gpudriven_indirect_p1");
        indirect_draw_buffer_phase2 = make_storage_buffer(device, sizeof(GPUDrawIndexedIndirectCommand) * new_capacity, "gpudriven_indirect_p2");
        material_buffer             = make_storage_buffer(device, sizeof(MaterialParams) * new_capacity, "gpudriven_materials");

        auto rb_desc     = GPUBufferDescriptor{};
        rb_desc.size     = sizeof(GPUDrawIndexedIndirectCommand) * new_capacity;
        rb_desc.usage    = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;
        rb_desc.label    = "gpudriven_readback_p1";
        readback_draw_p1 = device.create_buffer(rb_desc);
        rb_desc.label    = "gpudriven_readback_p2";
        readback_draw_p2 = device.create_buffer(rb_desc);

        current_instance_capacity = new_capacity;
        pending_readback_draws    = 0;
    }

    uint target_meshlets = std::max(settings.max_meshlets, required_meshlets);
    if (target_meshlets > current_meshlet_capacity) {
        uint new_capacity = compute_grown_capacity(current_meshlet_capacity, target_meshlets);

        destroy_buffer_if_valid(meshlet_desc_buffer);
        destroy_buffer_if_valid(visibility_history_buffer);
        destroy_buffer_if_valid(visible_meshlets_phase1);
        destroy_buffer_if_valid(visible_meshlets_phase2);

        meshlet_desc_buffer       = make_storage_buffer(device, sizeof(MeshletDesc) * new_capacity, "gpudriven_meshlet_descs");
        visibility_history_buffer = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_vis_history");
        visible_meshlets_phase1   = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_visible_meshlets_p1");
        visible_meshlets_phase2   = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_visible_meshlets_p2");
        current_meshlet_capacity  = new_capacity;
    }

    uint target_mesh_tasks = std::max(settings.max_mesh_task_batches, required_mesh_tasks);
    if (target_mesh_tasks > current_mesh_task_capacity) {
        uint new_capacity = compute_grown_capacity(current_mesh_task_capacity, target_mesh_tasks);

        destroy_buffer_if_valid(mesh_draw_commands_phase1);
        destroy_buffer_if_valid(mesh_draw_commands_phase2);

        mesh_draw_commands_phase1  = make_storage_buffer(device, sizeof(GPUDrawMeshTasksIndirectCommand) * new_capacity, "gpudriven_mesh_cmd_p1");
        mesh_draw_commands_phase2  = make_storage_buffer(device, sizeof(GPUDrawMeshTasksIndirectCommand) * new_capacity, "gpudriven_mesh_cmd_p2");
        current_mesh_task_capacity = new_capacity;
    }
}

void GPUDrivenResources::ensure_tile_capacity(GPUDevice device, uint required_tile_slots)
{
    if (required_tile_slots <= current_vis_tile_capacity) {
        return;
    }

    uint new_capacity = compute_grown_capacity(current_vis_tile_capacity, required_tile_slots);
    destroy_buffer_if_valid(vis_tile_coords_buffer);
    destroy_buffer_if_valid(vis_tile_flags_buffer);
    destroy_buffer_if_valid(vis_tile_offsets_buffer);
    vis_tile_coords_buffer    = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_vis_tile_coords");
    vis_tile_flags_buffer     = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_vis_tile_flags");
    vis_tile_offsets_buffer   = make_storage_buffer(device, sizeof(uint) * new_capacity, "gpudriven_vis_tile_offsets");
    current_vis_tile_capacity = new_capacity;
}
