import lyra;

static const uint SCAN_GROUP_SIZE = 256u;

struct PrefixSumParams
{
    uint count;
    uint pad0;
    uint pad1;
    uint pad2;
};

[[lyra::immediates]]
ConstantBuffer<PrefixSumParams> params;

[[lyra::binding(0, 0)]]
StructuredBuffer<uint> src_data;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<uint> dst_data;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<uint> block_sums;

groupshared uint s_data[SCAN_GROUP_SIZE];

/**
 * @brief Workgroup-level Blelloch exclusive prefix sum.
 *        Writes per-workgroup totals to block_sums[group_id].
 */
[shader("compute")]
[numthreads(SCAN_GROUP_SIZE, 1, 1)]
void cs_scan_local(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    uint tid = gt_id.x;
    uint gid = gp_id.x;
    uint idx = gid * SCAN_GROUP_SIZE + tid;

    s_data[tid] = (idx < params.count) ? src_data[idx] : 0u;
    GroupMemoryBarrierWithGroupSync();

    // Up-sweep (reduce)
    [unroll]
    for (uint stride = 1u; stride < SCAN_GROUP_SIZE; stride <<= 1u) {
        uint index = (tid + 1u) * stride * 2u - 1u;
        if (index < SCAN_GROUP_SIZE) {
            s_data[index] += s_data[index - stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (tid == 0u) {
        block_sums[gid]              = s_data[SCAN_GROUP_SIZE - 1u];
        s_data[SCAN_GROUP_SIZE - 1u] = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    // Down-sweep
    [unroll]
    for (uint stride = SCAN_GROUP_SIZE >> 1u; stride > 0u; stride >>= 1u) {
        uint index = (tid + 1u) * stride * 2u - 1u;
        if (index < SCAN_GROUP_SIZE) {
            uint temp              = s_data[index - stride];
            s_data[index - stride] = s_data[index];
            s_data[index] += temp;
        }
        GroupMemoryBarrierWithGroupSync();
    }

    if (idx < params.count) {
        dst_data[idx] = s_data[tid];
    }
}

/**
 * @brief Add scanned per-workgroup offsets (from block_sums) back into dst_data.
 */
[shader("compute")]
[numthreads(SCAN_GROUP_SIZE, 1, 1)]
void cs_scan_add(uint3 dt_id : SV_DispatchThreadID, uint3 gp_id : SV_GroupID)
{
    uint idx = dt_id.x;
    if (idx < params.count) {
        dst_data[idx] += block_sums[gp_id.x];
    }
}
