module MaterialClassify;

import lyra;
import GPUDriven.GPUDrivenCommon;

public struct MaterialClassifyParams
{
    public uint width;
    public uint height;
    public uint tiles_x;
    public uint tiles_y;
    public uint num_buckets;
    public uint max_tiles_per_bucket;
    public uint pad0;
    public uint pad1;
};

public struct DispatchIndirectCommand
{
    public uint group_count_x;
    public uint group_count_y;
    public uint group_count_z;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<MaterialClassifyParams> params;

[[lyra::binding(1, 0)]]
Texture2D<uint2> vis_buffer;

[[lyra::binding(2, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint> dispatch_args;

[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint> tile_coords;

[[lyra::binding(5, 0)]]
RWStructuredBuffer<uint> tile_flags;

[[lyra::binding(6, 0)]]
RWStructuredBuffer<uint> tile_offsets;

groupshared uint s_bucket_mask;

/**
 * @brief Pass 1: Record per-tile active shading-model bucket flags (0 or 1)
 *        without global atomic contention.
 */
[shader("compute")]
[numthreads(8, 8, 1)]
public void cs_classify_tiles(
    uint3 tid         : SV_DispatchThreadID,
    uint3 gid         : SV_GroupID,
    uint  group_index : SV_GroupIndex)
{
    if (group_index == 0u) {
        s_bucket_mask = 0u;
    }
    GroupMemoryBarrierWithGroupSync();

    if (tid.x < params.width && tid.y < params.height) {
        uint2 vis = vis_buffer.Load(int3(int2(tid.xy), 0));
        if (vis.x > 0u) {
            uint bucket = instances[vis.x - 1u].shading_model_bucket;
            if (bucket < 32u) {
                InterlockedOr(s_bucket_mask, 1u << bucket);
            }
        }
    }

    GroupMemoryBarrierWithGroupSync();

    if (group_index < params.num_buckets && group_index < 32u) {
        uint tile_idx = gid.y * params.tiles_x + gid.x;
        uint active   = ((s_bucket_mask & (1u << group_index)) != 0u) ? 1u : 0u;
        tile_flags[group_index * params.max_tiles_per_bucket + tile_idx] = active;
    }
}

/**
 * @brief Pass 2: Compact active tiles in deterministic scanline order using
 *        prefix-summed offsets and emit per-bucket DispatchIndirectCommand args.
 */
[shader("compute")]
[numthreads(256, 1, 1)]
public void cs_compact_tiles(uint3 dt_id : SV_DispatchThreadID)
{
    uint total = params.num_buckets * params.max_tiles_per_bucket;
    uint idx   = dt_id.x;
    if (idx >= total) {
        return;
    }

    uint bucket   = idx / params.max_tiles_per_bucket;
    uint tile_idx = idx % params.max_tiles_per_bucket;
    uint base     = tile_offsets[bucket * params.max_tiles_per_bucket];

    if (tile_flags[idx] != 0u) {
        uint ty         = tile_idx / params.tiles_x;
        uint tx         = tile_idx % params.tiles_x;
        uint local_slot = tile_offsets[idx] - base;
        tile_coords[bucket * params.max_tiles_per_bucket + local_slot] = (ty << 16u) | (tx & 0xFFFFu);
    }

    if (tile_idx == 0u) {
        uint end_offset = (bucket + 1u < params.num_buckets)
                              ? tile_offsets[(bucket + 1u) * params.max_tiles_per_bucket]
                              : (tile_offsets[total - 1u] + tile_flags[total - 1u]);
        dispatch_args[bucket * 3u + 0u] = end_offset - base;
        dispatch_args[bucket * 3u + 1u] = 1u;
        dispatch_args[bucket * 3u + 2u] = 1u;
    }
}
