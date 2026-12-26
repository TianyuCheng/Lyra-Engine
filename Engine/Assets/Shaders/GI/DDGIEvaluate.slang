import lyra;
import Common.Packing;
import GI.DDGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<DDGIParams>       params;
[[lyra::binding(1, 0)]]
Texture2D<float>                 depth_tex;
[[lyra::binding(2, 0)]]
Texture2D<float4>                irr_atlas;
[[lyra::binding(3, 0)]]
Texture2D<float2>                dist_atlas;
[[lyra::binding(4, 0)]]
StructuredBuffer<DDGIProbeState> probe_states;
[[lyra::binding(5, 0)]]
SamplerState                     linear_sampler;
[[lyra::binding(6, 0)]]
RWTexture2D<float4>              rw_gi_tex;
[[lyra::binding(7, 0)]]
Texture2D<float4>                normal_tex;

float3 reconstruct_world_pos(int2 pix, float raw_depth)
{
    float2 uv      = (float2(pix) + 0.5) / max(params.screen_res, float2(1.0));
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    return world_h.xyz / max(abs(world_h.w), 1e-6);
}

float3 reconstruct_world_normal(int2 pix, uint2 screen_dim, float3 world_p, float raw_depth, float3 view_dir)
{
    int2 px_l = int2(max(pix.x - 1, 0), pix.y);
    int2 px_r = int2(min(uint(pix.x + 1), screen_dim.x - 1u), pix.y);
    int2 px_u = int2(pix.x, max(pix.y - 1, 0));
    int2 px_d = int2(pix.x, min(uint(pix.y + 1), screen_dim.y - 1u));

    float dl = depth_tex.Load(int3(px_l, 0));
    float dr = depth_tex.Load(int3(px_r, 0));
    float du = depth_tex.Load(int3(px_u, 0));
    float dd = depth_tex.Load(int3(px_d, 0));

    bool  use_l = abs(dl - raw_depth) < abs(dr - raw_depth);
    bool  use_u = abs(du - raw_depth) < abs(dd - raw_depth);
    int2  px_h  = use_l ? px_l : px_r;
    int2  px_v  = use_u ? px_u : px_d;
    float dh    = use_l ? dl : dr;
    float dv    = use_u ? du : dd;

    float3 ph = (dh < 0.99999 && dh > 0.0) ? reconstruct_world_pos(px_h, dh) : world_p;
    float3 pv = (dv < 0.99999 && dv > 0.0) ? reconstruct_world_pos(px_v, dv) : world_p;

    float3 dx = use_l ? (world_p - ph) : (ph - world_p);
    float3 dy = use_u ? (world_p - pv) : (pv - world_p);

    float3 n    = cross(dy, dx);
    float  len2 = dot(n, n);
    if (len2 < 1e-10) {
        return view_dir;
    }
    n *= rsqrt(len2);
    if (dot(n, view_dir) < 0.0) {
        n = -n;
    }
    return n;
}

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
        rw_gi_tex[tid.xy] = float4(0.0);
        return;
    }

    float3 world_p  = reconstruct_world_pos(int2(tid.xy), raw_depth);
    float3 view_dir = normalize(params.camera_pos_max_dist.xyz - world_p);
    float3 normal   = (params.flags & 8u) != 0u
                        ? normalize(oct_decode(normal_tex.Load(int3(tid.xy, 0)).rg))
                        : reconstruct_world_normal(int2(tid.xy), screen_dim, world_p, raw_depth, view_dir);

    float3 irr = ddgi_sample_irradiance(
        irr_atlas,
        dist_atlas,
        probe_states,
        linear_sampler,
        world_p,
        normal,
        view_dir,
        params);

    rw_gi_tex[tid.xy] = float4(irr, 1.0);
}
