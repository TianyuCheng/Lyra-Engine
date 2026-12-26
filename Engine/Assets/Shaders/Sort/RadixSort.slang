import lyra;

static const uint RADIX_BITS       = 4u;
static const uint RADIX_BINS       = 16u;
static const uint RADIX_GROUP_SIZE = 256u;

struct RadixSortParams
{
    uint count;
    uint bit_offset; // 0, 4, 8, 12, 16, 20, 24, 28
    uint num_groups; // ceil(count / RADIX_GROUP_SIZE)
    uint pad;
};

[[lyra::immediates]]
ConstantBuffer<RadixSortParams> params;

[[lyra::binding(0, 0)]]
StructuredBuffer<uint> src_keys;

[[lyra::binding(1, 0)]]
StructuredBuffer<uint> src_values;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<uint> dst_keys;

[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint> dst_values;

[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint> histograms; // bin-major: [bin * num_groups + group_id]

groupshared uint s_hist[RADIX_BINS];
groupshared uint s_global_offset[RADIX_BINS];
groupshared uint s_scan[RADIX_GROUP_SIZE];

/**
 * @brief Pass 1: Compute per-workgroup 4-bit digit histograms in bin-major layout.
 *        Run PrefixSum over histograms (length 16 * num_groups) before cs_scatter.
 */
[shader("compute")]
[numthreads(RADIX_GROUP_SIZE, 1, 1)]
void cs_histogram(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    uint tid = gt_id.x;
    uint gid = gp_id.x;
    uint idx = gid * RADIX_GROUP_SIZE + tid;

    if (tid < RADIX_BINS) {
        s_hist[tid] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (idx < params.count) {
        uint digit = (src_keys[idx] >> params.bit_offset) & 0xFu;
        InterlockedAdd(s_hist[digit], 1u);
    }
    GroupMemoryBarrierWithGroupSync();

    if (tid < RADIX_BINS) {
        histograms[tid * params.num_groups + gid] = s_hist[tid];
    }
}

/**
 * @brief Pass 2: Compute stable per-workgroup ranks and scatter (key, value) pairs.
 */
[shader("compute")]
[numthreads(RADIX_GROUP_SIZE, 1, 1)]
void cs_scatter(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    uint tid = gt_id.x;
    uint gid = gp_id.x;
    uint idx = gid * RADIX_GROUP_SIZE + tid;

    if (tid < RADIX_BINS) {
        s_global_offset[tid] = histograms[tid * params.num_groups + gid];
    }
    GroupMemoryBarrierWithGroupSync();

    bool valid = (idx < params.count);
    uint key   = valid ? src_keys[idx] : 0u;
    uint val   = valid ? src_values[idx] : 0u;
    uint digit = valid ? ((key >> params.bit_offset) & 0xFu) : 0xFFFFFFFFu;

    uint dst_idx = 0u;
    for (uint bin = 0u; bin < RADIX_BINS; ++bin) {
        s_scan[tid] = (valid && digit == bin) ? 1u : 0u;
        GroupMemoryBarrierWithGroupSync();

        // Blelloch exclusive scan over s_scan[256]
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
                uint temp                 = s_scan[index - stride];
                s_scan[index - stride]    = s_scan[index];
                s_scan[index]            += temp;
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
