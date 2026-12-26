import lyra;
import GI.SurfelGICommon;

struct ClearHashPush
{
    uint clear_counters;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

[[lyra::immediates]]
ConstantBuffer<ClearHashPush> push;

[[lyra::binding(0, 0)]]
RWStructuredBuffer<uint> hash_table;
[[lyra::binding(1, 0)]]
RWStructuredBuffer<uint> counters;

[shader("compute")]
[numthreads(256, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (push.clear_counters != 0u && tid.x == 0u) {
        counters[0] = 0u;
        counters[1] = 0u;
    }

    uint total = SURFEL_HASH_BUCKETS * SURFEL_BUCKET_SLOTS;
    if (tid.x >= total) {
        return;
    }
    hash_table[tid.x] = SURFEL_INVALID_ID;
}
