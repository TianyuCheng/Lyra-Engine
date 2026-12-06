module MaterialClassify;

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

groupshared uint s_bucket_mask;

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
        if ((s_bucket_mask & (1u << group_index)) != 0u) {
            uint slot = 0u;
            InterlockedAdd(dispatch_args[group_index * 3u + 0u], 1u, slot);
            if (slot < params.max_tiles_per_bucket) {
                tile_coords[group_index * params.max_tiles_per_bucket + slot] = (gid.y << 16u) | (gid.x & 0xFFFFu);
            }
        }
    }
}
