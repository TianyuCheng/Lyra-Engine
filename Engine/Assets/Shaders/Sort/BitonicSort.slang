import lyra;

static const uint BITONIC_GROUP_SIZE = 256u;

struct BitonicSortParams
{
    uint count;        // Active element count; elements in [count, padded_count) are padded with sentinel
    uint padded_count; // Power-of-two buffer size >= count
    uint stage;        // Outer bitonic block size (power of 2, > BITONIC_GROUP_SIZE for cs_bitonic_global)
    uint substage;     // Inner compare distance (power of 2)
    uint descending;   // 0 = ascending, 1 = descending
    uint pad0;
    uint pad1;
    uint pad2;
};

[[lyra::immediates]]
ConstantBuffer<BitonicSortParams> params;

[[lyra::binding(0, 0)]]
RWStructuredBuffer<uint> keys;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<uint> values;

groupshared uint s_keys[BITONIC_GROUP_SIZE];
groupshared uint s_vals[BITONIC_GROUP_SIZE];

bool should_swap(uint a, uint b, bool dir_asc)
{
    return dir_asc ? (a > b) : (a < b);
}

/**
 * @brief Local shared-memory bitonic sort for stages k = 2 .. BITONIC_GROUP_SIZE.
 *        Also pads out-of-range tail slots [count, padded_count) with sentinel keys.
 */
[shader("compute")]
[numthreads(BITONIC_GROUP_SIZE, 1, 1)]
void cs_bitonic_local(uint3 gt_id : SV_GroupThreadID, uint3 gp_id : SV_GroupID)
{
    uint tid = gt_id.x;
    uint gid = gp_id.x;
    uint idx = gid * BITONIC_GROUP_SIZE + tid;

    uint sentinel = (params.descending != 0u) ? 0u : 0xFFFFFFFFu;
    bool valid    = (idx < params.count);
    s_keys[tid]   = valid ? keys[idx] : sentinel;
    s_vals[tid]   = valid ? values[idx] : 0u;
    GroupMemoryBarrierWithGroupSync();

    for (uint k = 2u; k <= BITONIC_GROUP_SIZE; k <<= 1u) {
        for (uint j = k >> 1u; j > 0u; j >>= 1u) {
            uint partner = tid ^ j;
            if (partner > tid) {
                uint global_i = gid * BITONIC_GROUP_SIZE + tid;
                bool dir_asc  = ((global_i & k) == 0u);
                if (params.descending != 0u) {
                    dir_asc = !dir_asc;
                }

                uint key_a = s_keys[tid];
                uint key_b = s_keys[partner];
                if (should_swap(key_a, key_b, dir_asc)) {
                    s_keys[tid]     = key_b;
                    s_keys[partner] = key_a;

                    uint val_a      = s_vals[tid];
                    s_vals[tid]     = s_vals[partner];
                    s_vals[partner] = val_a;
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }

    if (idx < params.padded_count) {
        keys[idx]   = s_keys[tid];
        values[idx] = s_vals[tid];
    }
}

/**
 * @brief Global bitonic compare-and-exchange pass for stages > BITONIC_GROUP_SIZE.
 */
[shader("compute")]
[numthreads(BITONIC_GROUP_SIZE, 1, 1)]
void cs_bitonic_global(uint3 dt_id : SV_DispatchThreadID)
{
    uint i       = dt_id.x;
    uint partner = i ^ params.substage;
    if (partner <= i || partner >= params.padded_count) {
        return;
    }

    bool dir_asc = ((i & params.stage) == 0u);
    if (params.descending != 0u) {
        dir_asc = !dir_asc;
    }

    uint key_a = keys[i];
    uint key_b = keys[partner];
    if (should_swap(key_a, key_b, dir_asc)) {
        keys[i]       = key_b;
        keys[partner] = key_a;

        uint val_a      = values[i];
        values[i]       = values[partner];
        values[partner] = val_a;
    }
}
