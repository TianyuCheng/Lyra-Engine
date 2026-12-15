#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/Passes/GPUSortPass.h>

using namespace lyra;

static constexpr uint SORT_GROUP_SIZE = 256u;
static constexpr uint RADIX_BINS      = 16u;

struct PrefixSumPushParams
{
    uint count;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct BitonicSortPushParams
{
    uint count;
    uint padded_count;
    uint stage;
    uint substage;
    uint descending;
    uint pad0;
    uint pad1;
    uint pad2;
};

struct RadixSortPushParams
{
    uint count;
    uint bit_offset;
    uint num_groups;
    uint pad;
};

struct PrepareIndirectPushParams
{
    uint count_offset_u32;
    uint max_count;
    uint emit_draw_args;
    uint pad;
};

struct RadixSortIndirectPushParams
{
    uint bit_offset;
    uint pad0;
    uint pad1;
    uint pad2;
};

static GPUBuffer create_indirect_storage_buffer(GPUDevice device, GPUSize64 size, CString label)
{
    GPUBufferDescriptor desc{};
    desc.label = label;
    desc.size  = std::max<GPUSize64>(size, 16);
    desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::INDIRECT | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST;
    return device.create_buffer(desc);
}

static GPUBuffer create_storage_buffer(GPUDevice device, GPUSize64 size, CString label)
{
    GPUBufferDescriptor desc{};
    desc.label = label;
    desc.size  = std::max<GPUSize64>(size, 16);
    desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST;
    return device.create_buffer(desc);
}

static void destroy_buffer_safe(GPUBuffer& buf)
{
    if (buf.valid()) {
        buf.destroy();
    }
    buf = {};
}

static uint next_pow2_u32(uint v)
{
    if (v <= 1u) {
        return 1u;
    }
    --v;
    v |= v >> 1u;
    v |= v >> 2u;
    v |= v >> 4u;
    v |= v >> 8u;
    v |= v >> 16u;
    return v + 1u;
}

#pragma region PrefixSumPass
bool PrefixSumPass::init(
    GPUDevice    dev,
    Compiler     compiler,
    ShaderCache* shader_cache,
    FileLoader*  file_loader)
{
    if (valid()) {
        return true;
    }

    device = dev;

    PipelineShaderDescriptor local_desc{};
    local_desc.module        = "sys://Shaders/Sort/PrefixSum.slang";
    local_desc.compute_entry = "cs_scan_local";

    auto scan_local_res = ComputePipelineBuilder(device, compiler, file_loader)
                              .with_shader(local_desc)
                              .with_shader_cache(shader_cache)
                              .with_label("prefix_sum_scan_local")
                              .build();
    if (!scan_local_res) {
        spdlog::error("{}", scan_local_res.error());
        return false;
    }
    scan_local_pipeline = std::move(*scan_local_res);

    PipelineShaderDescriptor add_desc{};
    add_desc.module        = "sys://Shaders/Sort/PrefixSum.slang";
    add_desc.compute_entry = "cs_scan_add";

    auto scan_add_res = ComputePipelineBuilder(device, compiler, file_loader)
                            .with_shader(add_desc)
                            .with_shader_cache(shader_cache)
                            .with_label("prefix_sum_scan_add")
                            .build();
    if (!scan_add_res) {
        spdlog::error("{}", scan_add_res.error());
        scan_local_pipeline.destroy();
        return false;
    }
    scan_add_pipeline = std::move(*scan_add_res);

    return true;
}

void PrefixSumPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    scan_local_pipeline.destroy();
    scan_add_pipeline.destroy();
    destroy_buffer_safe(block_sums_l1);
    destroy_buffer_safe(block_sums_l2);
    destroy_buffer_safe(block_sums_l3);
    destroy_buffer_safe(scanned_l1);
    destroy_buffer_safe(scanned_l2);
    capacity_l1 = 0;
    capacity_l2 = 0;
    device      = {};
}

void PrefixSumPass::ensure_capacity(uint max_count)
{
    if (!device.valid() || max_count == 0) {
        return;
    }

    const uint groups_l1 = (max_count + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;
    if (groups_l1 > capacity_l1) {
        destroy_buffer_safe(block_sums_l1);
        destroy_buffer_safe(scanned_l1);
        block_sums_l1 = create_storage_buffer(device, static_cast<GPUSize64>(groups_l1) * sizeof(uint), "prefix_sum_l1");
        scanned_l1    = create_storage_buffer(device, static_cast<GPUSize64>(groups_l1) * sizeof(uint), "prefix_sum_scanned_l1");
        capacity_l1   = groups_l1;
    }

    const uint groups_l2 = (groups_l1 + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;
    if (groups_l2 > capacity_l2) {
        destroy_buffer_safe(block_sums_l2);
        destroy_buffer_safe(scanned_l2);
        block_sums_l2 = create_storage_buffer(device, static_cast<GPUSize64>(groups_l2) * sizeof(uint), "prefix_sum_l2");
        scanned_l2    = create_storage_buffer(device, static_cast<GPUSize64>(groups_l2) * sizeof(uint), "prefix_sum_scanned_l2");
        capacity_l2   = groups_l2;
    }

    if (!block_sums_l3.valid()) {
        block_sums_l3 = create_storage_buffer(device, sizeof(uint) * 4, "prefix_sum_l3");
    }
}

void PrefixSumPass::execute(
    GPUCommandBuffer cmd,
    FrameArena&      arena,
    GPUBufferHandle  src,
    GPUBufferHandle  dst,
    uint             count)
{
    if (!valid() || count == 0) {
        return;
    }

    ensure_capacity(count);
    scan_recursive(cmd, arena, src, dst, count, 0u);
}

void PrefixSumPass::scan_recursive(
    GPUCommandBuffer cmd,
    FrameArena&      arena,
    GPUBufferHandle  src,
    GPUBufferHandle  dst,
    uint             count,
    uint             level)
{
    const uint num_groups = (count + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;

    GPUBufferHandle sum_out{};
    GPUBufferHandle sum_scanned{};
    if (level == 0u) {
        sum_out     = block_sums_l1.handle;
        sum_scanned = scanned_l1.handle;
    } else if (level == 1u) {
        sum_out     = block_sums_l2.handle;
        sum_scanned = scanned_l2.handle;
    } else {
        sum_out     = block_sums_l3.handle;
        sum_scanned = block_sums_l3.handle;
    }

    // 1. Local Blelloch scan per 256-element workgroup
    {
        Array<GPUBindGroupEntry, 3> entries{};
        entries[0].type          = GPUResourceType::BUFFER;
        entries[0].binding       = 0;
        entries[0].buffer.buffer = src;
        entries[1].type          = GPUResourceType::BUFFER;
        entries[1].binding       = 1;
        entries[1].buffer.buffer = dst;
        entries[2].type          = GPUResourceType::BUFFER;
        entries[2].binding       = 2;
        entries[2].buffer.buffer = sum_out;

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.layout  = scan_local_pipeline.layout.get_bind_group_layout(0);
        bg_desc.entries = entries;
        GPUBindGroup bg = arena.allocate(bg_desc, device);

        PrefixSumPushParams push{count, 0u, 0u, 0u};
        cmd.set_pipeline(scan_local_pipeline);
        cmd.set_bind_group(0, bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups(num_groups, 1u, 1u);
    }

    if (num_groups <= 1u) {
        return;
    }

    cmd.resource_barrier(state_transition(
        sum_out,
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
    cmd.resource_barrier(state_transition(
        dst,
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

    // 2. Recursively scan block sums
    scan_recursive(cmd, arena, sum_out, sum_scanned, num_groups, level + 1u);

    cmd.resource_barrier(state_transition(
        sum_scanned,
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
        unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

    // 3. Add scanned block offsets back into dst
    {
        Array<GPUBindGroupEntry, 2> entries{};
        entries[0].type          = GPUResourceType::BUFFER;
        entries[0].binding       = 1;
        entries[0].buffer.buffer = dst;
        entries[1].type          = GPUResourceType::BUFFER;
        entries[1].binding       = 2;
        entries[1].buffer.buffer = sum_scanned;

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.layout  = scan_add_pipeline.layout.get_bind_group_layout(0);
        bg_desc.entries = entries;
        GPUBindGroup bg = arena.allocate(bg_desc, device);

        PrefixSumPushParams push{count, 0u, 0u, 0u};
        cmd.set_pipeline(scan_add_pipeline);
        cmd.set_bind_group(0, bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups(num_groups, 1u, 1u);
    }
}
#pragma endregion PrefixSumPass

#pragma region BitonicSortPass
bool BitonicSortPass::init(
    GPUDevice    dev,
    Compiler     compiler,
    ShaderCache* shader_cache,
    FileLoader*  file_loader)
{
    if (valid()) {
        return true;
    }

    device = dev;

    PipelineShaderDescriptor local_desc{};
    local_desc.module        = "sys://Shaders/Sort/BitonicSort.slang";
    local_desc.compute_entry = "cs_bitonic_local";

    auto local_res = ComputePipelineBuilder(device, compiler, file_loader)
                         .with_shader(local_desc)
                         .with_shader_cache(shader_cache)
                         .with_label("bitonic_sort_local")
                         .build();
    if (!local_res) {
        spdlog::error("{}", local_res.error());
        return false;
    }
    local_pipeline = std::move(*local_res);

    PipelineShaderDescriptor global_desc{};
    global_desc.module        = "sys://Shaders/Sort/BitonicSort.slang";
    global_desc.compute_entry = "cs_bitonic_global";

    auto global_res = ComputePipelineBuilder(device, compiler, file_loader)
                          .with_shader(global_desc)
                          .with_shader_cache(shader_cache)
                          .with_label("bitonic_sort_global")
                          .build();
    if (!global_res) {
        spdlog::error("{}", global_res.error());
        local_pipeline.destroy();
        return false;
    }
    global_pipeline = std::move(*global_res);

    return true;
}

void BitonicSortPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    local_pipeline.destroy();
    global_pipeline.destroy();
    device = {};
}

void BitonicSortPass::execute(
    GPUCommandBuffer cmd,
    FrameArena&      arena,
    GPUBufferHandle  keys,
    GPUBufferHandle  values,
    uint             count,
    bool             descending)
{
    if (!valid() || count <= 1u) {
        return;
    }

    const uint padded_count = next_pow2_u32(std::max(SORT_GROUP_SIZE, count));
    const uint num_groups   = padded_count / SORT_GROUP_SIZE;

    Array<GPUBindGroupEntry, 2> entries{};
    entries[0].type          = GPUResourceType::BUFFER;
    entries[0].binding       = 0;
    entries[0].buffer.buffer = keys;
    entries[1].type          = GPUResourceType::BUFFER;
    entries[1].binding       = 1;
    entries[1].buffer.buffer = values;

    GPUBindGroupDescriptor bg_desc{};
    bg_desc.layout  = local_pipeline.layout.get_bind_group_layout(0);
    bg_desc.entries = entries;
    GPUBindGroup bg = arena.allocate(bg_desc, device);

    BitonicSortPushParams push{};
    push.count        = count;
    push.padded_count = padded_count;
    push.descending   = descending ? 1u : 0u;

    cmd.set_pipeline(local_pipeline);
    cmd.set_bind_group(0, bg);
    cmd.set_immediates(0, push);
    cmd.dispatch_workgroups(num_groups, 1u, 1u);

    for (uint stage = SORT_GROUP_SIZE * 2u; stage <= padded_count; stage <<= 1u) {
        for (uint substage = stage >> 1u; substage > 0u; substage >>= 1u) {
            cmd.resource_barrier(state_transition(
                keys,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
            cmd.resource_barrier(state_transition(
                values,
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

            push.stage    = stage;
            push.substage = substage;
            cmd.set_pipeline(global_pipeline);
            cmd.set_bind_group(0, bg);
            cmd.set_immediates(0, push);
            cmd.dispatch_workgroups(num_groups, 1u, 1u);
        }
    }
}
#pragma endregion BitonicSortPass

#pragma region RadixSortPass
bool RadixSortPass::init(
    GPUDevice    dev,
    Compiler     compiler,
    ShaderCache* shader_cache,
    FileLoader*  file_loader)
{
    if (valid()) {
        return true;
    }

    device = dev;

    if (!prefix_sum.init(device, compiler, shader_cache, file_loader)) {
        return false;
    }

    PipelineShaderDescriptor hist_desc{};
    hist_desc.module        = "sys://Shaders/Sort/RadixSort.slang";
    hist_desc.compute_entry = "cs_histogram";

    auto hist_res = ComputePipelineBuilder(device, compiler, file_loader)
                        .with_shader(hist_desc)
                        .with_shader_cache(shader_cache)
                        .with_label("radix_sort_histogram")
                        .build();
    if (!hist_res) {
        spdlog::error("{}", hist_res.error());
        prefix_sum.destroy();
        return false;
    }
    histogram_pipeline = std::move(*hist_res);

    PipelineShaderDescriptor scatter_desc{};
    scatter_desc.module        = "sys://Shaders/Sort/RadixSort.slang";
    scatter_desc.compute_entry = "cs_scatter";

    auto scatter_res = ComputePipelineBuilder(device, compiler, file_loader)
                           .with_shader(scatter_desc)
                           .with_shader_cache(shader_cache)
                           .with_label("radix_sort_scatter")
                           .build();
    if (!scatter_res) {
        spdlog::error("{}", scatter_res.error());
        histogram_pipeline.destroy();
        prefix_sum.destroy();
        return false;
    }
    scatter_pipeline = std::move(*scatter_res);

    auto build_indirect_pipe = [&](CString entry, CString label) -> ComputePipelineBundle {
        PipelineShaderDescriptor shader_desc{};
        shader_desc.module        = "sys://Shaders/Sort/RadixSortIndirect.slang";
        shader_desc.compute_entry = entry;
        auto res                  = ComputePipelineBuilder(device, compiler, file_loader)
                                        .with_shader(shader_desc)
                                        .with_shader_cache(shader_cache)
                                        .with_label(label)
                                        .build();
        if (!res) {
            spdlog::error("{}", res.error());
            return {};
        }
        return std::move(*res);
    };

    prepare_indirect_pipeline   = build_indirect_pipe("cs_prepare_indirect_sort", "radix_sort_prepare_indirect");
    histogram_indirect_pipeline = build_indirect_pipe("cs_histogram_indirect", "radix_sort_histogram_indirect");
    scatter_indirect_pipeline   = build_indirect_pipe("cs_scatter_indirect", "radix_sort_scatter_indirect");
    if (!prepare_indirect_pipeline.valid() || !histogram_indirect_pipeline.valid() || !scatter_indirect_pipeline.valid()) {
        prepare_indirect_pipeline.destroy();
        histogram_indirect_pipeline.destroy();
        scatter_indirect_pipeline.destroy();
        scatter_pipeline.destroy();
        histogram_pipeline.destroy();
        prefix_sum.destroy();
        return false;
    }

    indirect_dispatch_args = create_indirect_storage_buffer(device, sizeof(GPUDispatchIndirectCommand), "radix_sort_indirect_dispatch");
    indirect_sort_state    = create_storage_buffer(device, 16u, "radix_sort_indirect_state");
    dummy_draw_indirect    = create_indirect_storage_buffer(device, sizeof(GPUDrawIndirectCommand), "radix_sort_dummy_draw_indirect");

    return true;
}

void RadixSortPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    histogram_pipeline.destroy();
    scatter_pipeline.destroy();
    prepare_indirect_pipeline.destroy();
    histogram_indirect_pipeline.destroy();
    scatter_indirect_pipeline.destroy();
    prefix_sum.destroy();
    destroy_buffer_safe(temp_keys);
    destroy_buffer_safe(temp_values);
    destroy_buffer_safe(histograms);
    destroy_buffer_safe(scanned_histograms);
    destroy_buffer_safe(indirect_dispatch_args);
    destroy_buffer_safe(indirect_sort_state);
    destroy_buffer_safe(dummy_draw_indirect);
    element_capacity = 0;
    hist_capacity    = 0;
    device           = {};
}

void RadixSortPass::ensure_capacity(uint max_count)
{
    if (!device.valid() || max_count == 0) {
        return;
    }

    if (max_count > element_capacity) {
        destroy_buffer_safe(temp_keys);
        destroy_buffer_safe(temp_values);
        const GPUSize64 bytes = static_cast<GPUSize64>(max_count) * sizeof(uint);
        temp_keys             = create_storage_buffer(device, bytes, "radix_sort_temp_keys");
        temp_values           = create_storage_buffer(device, bytes, "radix_sort_temp_values");
        element_capacity      = max_count;
    }

    const uint num_groups  = (max_count + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;
    const uint hist_length = num_groups * RADIX_BINS;
    if (hist_length > hist_capacity) {
        destroy_buffer_safe(histograms);
        destroy_buffer_safe(scanned_histograms);
        const GPUSize64 hist_bytes = static_cast<GPUSize64>(hist_length) * sizeof(uint);
        histograms                 = create_storage_buffer(device, hist_bytes, "radix_sort_histograms");
        scanned_histograms         = create_storage_buffer(device, hist_bytes, "radix_sort_scanned_histograms");
        hist_capacity              = hist_length;
    }

    prefix_sum.ensure_capacity(hist_length);
}

void RadixSortPass::execute(
    GPUCommandBuffer cmd,
    FrameArena&      arena,
    GPUBufferHandle  keys,
    GPUBufferHandle  values,
    uint             count)
{
    if (!valid() || count <= 1u) {
        return;
    }

    ensure_capacity(count);

    const uint num_groups  = (count + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;
    const uint hist_length = num_groups * RADIX_BINS;

    for (uint pass = 0u; pass < 8u; ++pass) {
        const bool            even       = (pass & 1u) == 0u;
        const GPUBufferHandle src_k      = even ? keys : temp_keys.handle;
        const GPUBufferHandle src_v      = even ? values : temp_values.handle;
        const GPUBufferHandle dst_k      = even ? temp_keys.handle : keys;
        const GPUBufferHandle dst_v      = even ? temp_values.handle : values;
        const uint            bit_offset = pass * 4u;

        Array<GPUBindGroupEntry, 2> hist_entries{};
        hist_entries[0].type          = GPUResourceType::BUFFER;
        hist_entries[0].binding       = 0;
        hist_entries[0].buffer.buffer = src_k;
        hist_entries[1].type          = GPUResourceType::BUFFER;
        hist_entries[1].binding       = 4;
        hist_entries[1].buffer.buffer = histograms.handle;

        GPUBindGroupDescriptor hist_bg_desc{};
        hist_bg_desc.layout  = histogram_pipeline.layout.get_bind_group_layout(0);
        hist_bg_desc.entries = hist_entries;
        GPUBindGroup hist_bg = arena.allocate(hist_bg_desc, device);

        RadixSortPushParams push{count, bit_offset, num_groups, 0u};
        cmd.set_pipeline(histogram_pipeline);
        cmd.set_bind_group(0, hist_bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups(num_groups, 1u, 1u);

        cmd.resource_barrier(state_transition(
            histograms.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

        prefix_sum.execute(cmd, arena, histograms.handle, scanned_histograms.handle, hist_length);

        cmd.resource_barrier(state_transition(
            scanned_histograms.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

        Array<GPUBindGroupEntry, 5> scatter_entries{};
        scatter_entries[0].type          = GPUResourceType::BUFFER;
        scatter_entries[0].binding       = 0;
        scatter_entries[0].buffer.buffer = src_k;
        scatter_entries[1].type          = GPUResourceType::BUFFER;
        scatter_entries[1].binding       = 1;
        scatter_entries[1].buffer.buffer = src_v;
        scatter_entries[2].type          = GPUResourceType::BUFFER;
        scatter_entries[2].binding       = 2;
        scatter_entries[2].buffer.buffer = dst_k;
        scatter_entries[3].type          = GPUResourceType::BUFFER;
        scatter_entries[3].binding       = 3;
        scatter_entries[3].buffer.buffer = dst_v;
        scatter_entries[4].type          = GPUResourceType::BUFFER;
        scatter_entries[4].binding       = 4;
        scatter_entries[4].buffer.buffer = scanned_histograms.handle;

        GPUBindGroupDescriptor scatter_bg_desc{};
        scatter_bg_desc.layout  = scatter_pipeline.layout.get_bind_group_layout(0);
        scatter_bg_desc.entries = scatter_entries;
        GPUBindGroup scatter_bg = arena.allocate(scatter_bg_desc, device);

        cmd.set_pipeline(scatter_pipeline);
        cmd.set_bind_group(0, scatter_bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups(num_groups, 1u, 1u);

        cmd.resource_barrier(state_transition(
            dst_k,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
        cmd.resource_barrier(state_transition(
            dst_v,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
    }
}

void RadixSortPass::execute_indirect(
    GPUCommandBuffer cmd,
    FrameArena&      arena,
    GPUBufferHandle  keys,
    GPUBufferHandle  values,
    GPUBufferHandle  count_buffer,
    uint             max_count,
    GPUSize64        count_offset,
    GPUBufferHandle  out_draw_indirect)
{
    if (!valid() || max_count == 0u || !count_buffer.valid()) {
        return;
    }

    ensure_capacity(max_count);

    // 0. Compute indirect dispatch args, clamped sort state, and optional draw-indirect command
    {
        const bool                  emit_draw = out_draw_indirect.valid();
        Array<GPUBindGroupEntry, 4> prep_entries{};
        prep_entries[0].type          = GPUResourceType::BUFFER;
        prep_entries[0].binding       = 6;
        prep_entries[0].buffer.buffer = count_buffer;
        prep_entries[1].type          = GPUResourceType::BUFFER;
        prep_entries[1].binding       = 7;
        prep_entries[1].buffer.buffer = indirect_sort_state.handle;
        prep_entries[2].type          = GPUResourceType::BUFFER;
        prep_entries[2].binding       = 8;
        prep_entries[2].buffer.buffer = indirect_dispatch_args.handle;
        prep_entries[3].type          = GPUResourceType::BUFFER;
        prep_entries[3].binding       = 9;
        prep_entries[3].buffer.buffer = emit_draw ? out_draw_indirect : dummy_draw_indirect.handle;

        GPUBindGroupDescriptor prep_bg_desc{};
        prep_bg_desc.layout  = prepare_indirect_pipeline.layout.get_bind_group_layout(0);
        prep_bg_desc.entries = prep_entries;
        GPUBindGroup prep_bg = arena.allocate(prep_bg_desc, device);

        PrepareIndirectPushParams prep_push{
            static_cast<uint>(count_offset / sizeof(uint)),
            max_count,
            emit_draw ? 1u : 0u,
            0u,
        };
        cmd.set_pipeline(prepare_indirect_pipeline);
        cmd.set_bind_group(0, prep_bg);
        cmd.set_immediates(0, prep_push);
        cmd.dispatch_workgroups(1u, 1u, 1u);

        cmd.resource_barrier(state_transition(
            indirect_sort_state.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));
        cmd.resource_barrier(state_transition(
            indirect_dispatch_args.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            indirect_argument_state()));
    }

    if (max_count <= 1u) {
        return;
    }

    const uint max_groups      = (max_count + SORT_GROUP_SIZE - 1u) / SORT_GROUP_SIZE;
    const uint max_hist_length = max_groups * RADIX_BINS;

    for (uint pass = 0u; pass < 8u; ++pass) {
        const bool            even       = (pass & 1u) == 0u;
        const GPUBufferHandle src_k      = even ? keys : temp_keys.handle;
        const GPUBufferHandle src_v      = even ? values : temp_values.handle;
        const GPUBufferHandle dst_k      = even ? temp_keys.handle : keys;
        const GPUBufferHandle dst_v      = even ? temp_values.handle : values;
        const uint            bit_offset = pass * 4u;

        Array<GPUBindGroupEntry, 3> hist_entries{};
        hist_entries[0].type          = GPUResourceType::BUFFER;
        hist_entries[0].binding       = 0;
        hist_entries[0].buffer.buffer = src_k;
        hist_entries[1].type          = GPUResourceType::BUFFER;
        hist_entries[1].binding       = 4;
        hist_entries[1].buffer.buffer = histograms.handle;
        hist_entries[2].type          = GPUResourceType::BUFFER;
        hist_entries[2].binding       = 5;
        hist_entries[2].buffer.buffer = indirect_sort_state.handle;

        GPUBindGroupDescriptor hist_bg_desc{};
        hist_bg_desc.layout  = histogram_indirect_pipeline.layout.get_bind_group_layout(0);
        hist_bg_desc.entries = hist_entries;
        GPUBindGroup hist_bg = arena.allocate(hist_bg_desc, device);

        RadixSortIndirectPushParams push{bit_offset, 0u, 0u, 0u};
        cmd.set_pipeline(histogram_indirect_pipeline);
        cmd.set_bind_group(0, hist_bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups_indirect(indirect_dispatch_args, 0u);

        cmd.resource_barrier(state_transition(
            histograms.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

        prefix_sum.execute(cmd, arena, histograms.handle, scanned_histograms.handle, max_hist_length);

        cmd.resource_barrier(state_transition(
            scanned_histograms.handle,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

        Array<GPUBindGroupEntry, 6> scatter_entries{};
        scatter_entries[0].type          = GPUResourceType::BUFFER;
        scatter_entries[0].binding       = 0;
        scatter_entries[0].buffer.buffer = src_k;
        scatter_entries[1].type          = GPUResourceType::BUFFER;
        scatter_entries[1].binding       = 1;
        scatter_entries[1].buffer.buffer = src_v;
        scatter_entries[2].type          = GPUResourceType::BUFFER;
        scatter_entries[2].binding       = 2;
        scatter_entries[2].buffer.buffer = dst_k;
        scatter_entries[3].type          = GPUResourceType::BUFFER;
        scatter_entries[3].binding       = 3;
        scatter_entries[3].buffer.buffer = dst_v;
        scatter_entries[4].type          = GPUResourceType::BUFFER;
        scatter_entries[4].binding       = 4;
        scatter_entries[4].buffer.buffer = scanned_histograms.handle;
        scatter_entries[5].type          = GPUResourceType::BUFFER;
        scatter_entries[5].binding       = 5;
        scatter_entries[5].buffer.buffer = indirect_sort_state.handle;

        GPUBindGroupDescriptor scatter_bg_desc{};
        scatter_bg_desc.layout  = scatter_indirect_pipeline.layout.get_bind_group_layout(0);
        scatter_bg_desc.entries = scatter_entries;
        GPUBindGroup scatter_bg = arena.allocate(scatter_bg_desc, device);

        cmd.set_pipeline(scatter_indirect_pipeline);
        cmd.set_bind_group(0, scatter_bg);
        cmd.set_immediates(0, push);
        cmd.dispatch_workgroups_indirect(indirect_dispatch_args, 0u);

        cmd.resource_barrier(state_transition(
            dst_k,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
        cmd.resource_barrier(state_transition(
            dst_v,
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
            unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
    }
}
#pragma endregion RadixSortPass
