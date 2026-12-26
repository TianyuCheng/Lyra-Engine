import lyra;
import GI.VoxelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VoxelGIParams> params;
[[lyra::binding(1, 0)]]
RWStructuredBuffer<uint>      accum_buffer;

[shader("compute")]
[numthreads(4, 4, 4)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint res = params.clipmap_res;
    if (tid.x >= res || tid.y >= res || tid.z >= res) {
        return;
    }

    uint cascades = min(params.cascade_count, VOXEL_MAX_CASCADES);
    for (uint c = 0u; c < cascades; ++c) {
        uint base_idx = voxel_linear_index(c, tid, res) * 4u;
        accum_buffer[base_idx + 0u] = 0u;
        accum_buffer[base_idx + 1u] = 0u;
        accum_buffer[base_idx + 2u] = 0u;
        accum_buffer[base_idx + 3u] = 0u;
    }
}
