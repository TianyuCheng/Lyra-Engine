import lyra;
import GI.SurfelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SurfelGIParams> params;
[[lyra::binding(1, 0)]]
StructuredBuffer<GPUSurfel>    surfels;
[[lyra::binding(2, 0)]]
StructuredBuffer<uint>         counters;
[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint>       hash_table;

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint count = min(counters[0], params.max_surfels);
    if (tid.x >= count) {
        return;
    }

    GPUSurfel s = surfels[tid.x];
    if (s.albedo_valid.w <= 0.0) {
        return;
    }

    int3 cell = world_to_surfel_cell(s.pos_radius.xyz, params.cell_size);
    uint h    = surfel_hash_cell(cell);

    for (uint slot = 0u; slot < SURFEL_BUCKET_SLOTS; ++slot) {
        uint prev;
        InterlockedCompareExchange(hash_table[h * SURFEL_BUCKET_SLOTS + slot], SURFEL_INVALID_ID, tid.x, prev);
        if (prev == SURFEL_INVALID_ID) {
            break;
        }
    }
}
