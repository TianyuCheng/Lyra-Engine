import lyra;

static const uint RADIX_BINS       = 16u;
static const uint RADIX_GROUP_SIZE = 256u;

struct RadixSortIndirectState
{
    uint count;
    uint num_groups;
    uint hist_length;
    uint pad;
};

struct DispatchIndirectCommand
{
    uint x;
    uint y;
    uint z;
};

struct DrawIndirectCommand
{
    uint vertex_count;
    uint instance_count;
    uint first_vertex;
    uint first_instance;
};

struct RadixSortIndirectParams
{
    uint arg0; // cs_prepare_indirect_sort: count_offset_u32 | cs_histogram/scatter_indirect: bit_offset
    uint arg1; // cs_prepare_indirect_sort: max_count
    uint arg2; // cs_prepare_indirect_sort: emit_draw_args
    uint arg3; // reserved
};

[[lyra::immediates]]
ConstantBuffer<RadixSortIndirectParams> params;

// -----------------------------------------------------------------------------
// Pass 0: Prepare indirect dispatch, sort state, and optional draw-indirect args
// -----------------------------------------------------------------------------

[[lyra::binding(6, 0)]]
StructuredBuffer<uint> count_buffer;

[[lyra::binding(7, 0)]]
RWStructuredBuffer<RadixSortIndirectState> out_state;

[[lyra::binding(8, 0)]]
RWStructuredBuffer<DispatchIndirectCommand> out_dispatch_args;

[[lyra::binding(9, 0)]]
RWStructuredBuffer<DrawIndirectCommand> out_draw_args;

[shader("compute")]
[numthreads(1, 1, 1)]
void cs_prepare_indirect_sort(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x != 0u) {
        return;
    }

    uint raw_count   = count_buffer[params.arg0];
    uint count       = min(raw_count, params.arg1);
    uint num_groups  = (count + RADIX_GROUP_SIZE - 1u) / RADIX_GROUP_SIZE;
    uint hist_length = num_groups * RADIX_BINS;

    RadixSortIndirectState state;
    state.count       = count;
    state.num_groups  = num_groups;
    state.hist_length = hist_length;
    state.pad         = 0u;
    out_state[0]      = state;

    DispatchIndirectCommand dispatch_cmd;
    dispatch_cmd.x       = num_groups;
    dispatch_cmd.y       = 1u;
    dispatch_cmd.z       = 1u;
    out_dispatch_args[0] = dispatch_cmd;

    if (params.arg2 != 0u) {
        DrawIndirectCommand draw_cmd;
        draw_cmd.vertex_count   = 6u;
        draw_cmd.instance_count = count;
        draw_cmd.first_vertex   = 0u;
        draw_cmd.first_instance = 0u;
        out_draw_args[0]        = draw_cmd;
    }
}

// -----------------------------------------------------------------------------
// Pass 1 & 2: Indirect 4-bit LSD Radix Sort (Histogram + Scatter)
// -----------------------------------------------------------------------------

[[lyra::binding(0, 0)]]
StructuredBuffer<uint> src_keys;

[[lyra::binding(1, 0)]]
StructuredBuffer<uint> src_values;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<uint> dst_keys;

[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint> dst_values;

[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint> histograms;

[[lyra::binding(5, 0)]]
StructuredBuffer<RadixSortIndirectState> sort_state;

groupshared uint s_hist[RADIX_BINS];
groupshared uint s_global_offset[RADIX_BINS];
groupshared uint s_scan[RADIX_GROUP_SIZE];

[shader("compute")]
[numthreads(RADIX_GROUP_SIZE, 1, 1)]
void cs_histogram_indirect(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    RadixSortIndirectState st  = sort_state[0];
    uint                   tid = gt_id.x;
    uint                   gid = gp_id.x;
    if (st.count <= 1u || gid >= st.num_groups) {
        return;
    }

    uint idx = gid * RADIX_GROUP_SIZE + tid;

    if (tid < RADIX_BINS) {
        s_hist[tid] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (idx < st.count) {
        uint digit = (src_keys[idx] >> params.arg0) & 0xFu;
        InterlockedAdd(s_hist[digit], 1u);
    }
    GroupMemoryBarrierWithGroupSync();

    if (tid < RADIX_BINS) {
        histograms[tid * st.num_groups + gid] = s_hist[tid];
    }
}

[shader("compute")]
[numthreads(RADIX_GROUP_SIZE, 1, 1)]
void cs_scatter_indirect(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    RadixSortIndirectState st  = sort_state[0];
    uint                   tid = gt_id.x;
    uint                   gid = gp_id.x;
    if (st.count <= 1u || gid >= st.num_groups) {
        return;
    }

    uint idx = gid * RADIX_GROUP_SIZE + tid;

    if (tid < RADIX_BINS) {
        s_global_offset[tid] = histograms[tid * st.num_groups + gid];
    }
    GroupMemoryBarrierWithGroupSync();

    bool valid = (idx < st.count);
    uint key   = valid ? src_keys[idx] : 0u;
    uint val   = valid ? src_values[idx] : 0u;
    uint digit = valid ? ((key >> params.arg0) & 0xFu) : 0xFFFFFFFFu;

    uint dst_idx = 0u;
    for (uint bin = 0u; bin < RADIX_BINS; ++bin) {
        s_scan[tid] = (valid && digit == bin) ? 1u : 0u;
        GroupMemoryBarrierWithGroupSync();

        [unroll]
        for (uint stride = 1u; stride < RADIX_GROUP_SIZE; stride <<= 1u) {
            uint index = (tid + 1u) * stride * 2u - 1u;
            if (index < RADIX_GROUP_SIZE) {
                s_scan[index] += s_scan[index - stride];
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (tid == 0u) {
            s_scan[RADIX_GROUP_SIZE - 1u] = 0u;
        }
        GroupMemoryBarrierWithGroupSync();

        [unroll]
        for (uint stride = RADIX_GROUP_SIZE >> 1u; stride > 0u; stride >>= 1u) {
            uint index = (tid + 1u) * stride * 2u - 1u;
            if (index < RADIX_GROUP_SIZE) {
                uint temp              = s_scan[index - stride];
                s_scan[index - stride] = s_scan[index];
                s_scan[index]         += temp;
            }
            GroupMemoryBarrierWithGroupSync();
        }

        if (valid && digit == bin) {
            dst_idx = s_global_offset[bin] + s_scan[tid];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (valid) {
        dst_keys[dst_idx]   = key;
        dst_values[dst_idx] = val;
    }
}
