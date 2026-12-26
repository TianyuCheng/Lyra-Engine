import lyra;
import Common.Packing;
import GI.SurfelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SurfelGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float>               depth_tex;
[[lyra::binding(2, 0)]]
StructuredBuffer<GPUSurfel>    surfels;
[[lyra::binding(3, 0)]]
StructuredBuffer<uint>         hash_table;
[[lyra::binding(4, 0)]]
RWTexture2D<float4>            rw_gi_tex;
[[lyra::binding(5, 0)]]
Texture2D<float4>              normal_tex;
[[lyra::binding(6, 0)]]
Texture2D<float2>              occlusion_atlas;
[[lyra::binding(7, 0)]]
SamplerState                   linear_sampler;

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
    float3 normal   = params._pad0 != 0u
                        ? normalize(oct_decode(normal_tex.Load(int3(tid.xy, 0)).rg))
                        : reconstruct_world_normal(int2(tid.xy), screen_dim, world_p, raw_depth, view_dir);

    int3   center_cell = world_to_surfel_cell(world_p, params.cell_size);
    float3 irr_sum     = float3(0.0);
    float  w_sum       = 0.0;

    for (int dz = -1; dz <= 1; ++dz) {
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                uint h = surfel_hash_cell(center_cell + int3(dx, dy, dz));
                for (uint slot = 0u; slot < SURFEL_BUCKET_SLOTS; ++slot) {
                    uint sid = hash_table[h * SURFEL_BUCKET_SLOTS + slot];
                    if (sid == SURFEL_INVALID_ID) {
                        break;
                    }
                    GPUSurfel s      = surfels[sid];
                    float3    to_p   = world_p - s.pos_radius.xyz;
                    float     dist   = length(to_p);
                    // Clamp evaluation radius <= cell_size so 3x3x3 cell lookup never clips surfels on cell boundaries
                    float  radius = min(max(s.pos_radius.w * 2.0, 1e-4), params.cell_size);
                    float  ndot   = max(0.0, dot(normal, s.normal_frame.xyz));
                    if (dist < radius && ndot > 0.05) {
                        float t          = saturate(1.0 - dist / radius);
                        float plane_dist = abs(dot(to_p, s.normal_frame.xyz));
                        float plane_w    = saturate(1.0 - plane_dist / max(s.pos_radius.w * 0.75, 0.05));
                        float cheb_w     = 1.0;
                        if (dist > 0.05) {
                            float2 occ_uv = surfel_occ_uv_for_dir(sid, params.max_surfels, to_p / dist);
                            float2 occ    = occlusion_atlas.SampleLevel(linear_sampler, occ_uv, 0.0).rg;
                            float  mean_d = occ.x;
                            if (dist > mean_d) {
                                float var  = max(occ.y - mean_d * mean_d, 0.0025);
                                float diff = dist - mean_d;
                                float c    = var / (var + diff * diff + 0.005);
                                cheb_w     = max(c * c * c, 0.02);
                            }
                        }
                        float w = t * t * (3.0 - 2.0 * t) * ndot * plane_w * cheb_w;
                        irr_sum += s.irradiance_count.rgb * w;
                        w_sum   += w;
                    }
                }
            }
        }
    }

    float3 result = w_sum > 1e-5 ? (irr_sum / w_sum) : float3(0.0);
    rw_gi_tex[tid.xy] = float4(result, saturate(w_sum));
}
