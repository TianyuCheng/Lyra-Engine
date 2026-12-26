import lyra;
import GI.VoxelGICommon;

struct ResolvePush
{
    uint cascade_index;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

[[lyra::immediates]]
ConstantBuffer<ResolvePush> push;

[[lyra::binding(0, 0)]]
ConstantBuffer<VoxelGIParams>    params;
[[lyra::binding(1, 0)]]
StructuredBuffer<uint>           accum_buffer;
[[lyra::binding(2, 0)]]
StructuredBuffer<GPUVoxelProxy>  proxies;
[[lyra::binding(3, 0)]]
RWTexture3D<float4>              out_radiance;

[shader("compute")]
[numthreads(4, 4, 4)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint res = params.clipmap_res;
    if (tid.x >= res || tid.y >= res || tid.z >= res) {
        return;
    }

    uint c        = push.cascade_index;
    uint base_idx = voxel_linear_index(c, tid, res) * 4u;

    uint count = accum_buffer[base_idx + 3u];
    if (count > 0u) {
        float3 sum_rgb = float3(
            float(accum_buffer[base_idx + 0u]),
            float(accum_buffer[base_idx + 1u]),
            float(accum_buffer[base_idx + 2u]));
        float3 radiance  = sum_rgb / (VOXEL_FIXED_SCALE * float(count));
        out_radiance[tid] = float4(radiance, 1.0);
        return;
    }

    // Fallback: inject off-screen scene proxies (emissive + ambient + approximate sun)
    float4 origin_size = params.cascade_origin_size[c];
    float3 world_p     = voxel_to_world(tid, origin_size);
    float  half_v      = origin_size.w * 0.5;

    float3 proxy_radiance = float3(0.0);
    float  proxy_alpha    = 0.0;

    uint pcount = min(params.proxy_count, 512u);
    for (uint i = 0u; i < pcount; ++i) {
        GPUVoxelProxy p = proxies[i];
        float3 bmin = p.aabb_min_pad.xyz - float3(half_v);
        float3 bmax = p.aabb_max_pad.xyz + float3(half_v);
        if (all(world_p >= bmin) && all(world_p <= bmax)) {
            float3 albedo   = p.albedo_pad.rgb;
            float3 emissive = p.emissive_pad.rgb;
            // Off-screen proxy fallback: inject emissive + subtle ambient (avoid false direct sun in shadowed interiors)
            float3 amb_lit  = albedo * params.ambient_color_pad.rgb * params.sun_color_ambient.w;
            proxy_radiance += emissive + amb_lit;
            proxy_alpha     = 1.0;
        }
    }

    out_radiance[tid] = float4(proxy_radiance, proxy_alpha);
}
