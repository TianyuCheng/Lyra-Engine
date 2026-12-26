import lyra;
import GI.VoxelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VoxelGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>             color_tex;
[[lyra::binding(2, 0)]]
Texture2D<float>              depth_tex;
[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint>      accum_buffer;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    float raw_depth = depth_tex.Load(int3(tid.xy, 0));
    if (raw_depth >= 0.99999 || raw_depth <= 0.0) {
        return;
    }

    float2 uv      = (float2(tid.xy) + 0.5) / max(params.screen_res, float2(1.0));
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    float3 world_p = world_h.xyz / max(abs(world_h.w), 1e-6);

    float3 radiance = clamp(color_tex.Load(int3(tid.xy, 0)).rgb, float3(0.0), float3(64.0));
    uint3  fixed_rgb = uint3(radiance * VOXEL_FIXED_SCALE);

    uint res      = params.clipmap_res;
    uint cascades = min(params.cascade_count, VOXEL_MAX_CASCADES);
    for (uint c = 0u; c < cascades; ++c) {
        int3 vcoord;
        if (world_to_voxel(world_p, params.cascade_origin_size[c], res, vcoord)) {
            uint base_idx = voxel_linear_index(c, uint3(vcoord), res) * 4u;
            uint prev;
            InterlockedAdd(accum_buffer[base_idx + 0u], fixed_rgb.x, prev);
            InterlockedAdd(accum_buffer[base_idx + 1u], fixed_rgb.y, prev);
            InterlockedAdd(accum_buffer[base_idx + 2u], fixed_rgb.z, prev);
            InterlockedAdd(accum_buffer[base_idx + 3u], 1u, prev);
        }
    }
}
