import lyra;
import Common.Denoising;
import Common.Packing;
import GI.SSGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SSGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>          accum_ssgi;
[[lyra::binding(2, 0)]]
Texture2D<float>           depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float4>          normal_tex;
[[lyra::binding(4, 0)]]
RWTexture2D<float4>        rw_filtered_ssgi;

static float3 load_world_normal(
    int2             pix,
    uint2            screen_dim,
    float3           world_p,
    float            raw_d,
    float3           cam_pos_ws)
{
    float3 view_dir = normalize(cam_pos_ws - world_p);
    if (params.has_normal_tex != 0u) {
        float2 oct_n = normal_tex.Load(int3(pix, 0)).rg;
        float3 n     = oct_decode(oct_n);
        if (dot(n, n) > 1e-4) {
            return normalize(n);
        }
    }
    return ssgi_reconstruct_world_normal(pix, screen_dim, depth_tex, world_p, raw_d, view_dir, params);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    int2   pix    = int2(tid.xy);
    float4 center = accum_ssgi.Load(int3(pix, 0));
    float  raw_d  = depth_tex.Load(int3(pix, 0));
    if (raw_d >= 0.99999 || raw_d <= 0.0) {
        rw_filtered_ssgi[tid.xy] = center;
        return;
    }

    float3 cam_pos_ws = ssgi_camera_world_pos(params.view_matrix);
    float3 world_c    = ssgi_reconstruct_world_pos(pix, raw_d, params);
    float3 view_c     = mul(float4(world_c, 1.0), params.view_matrix).xyz;
    float  z_c        = abs(view_c.z);
    float3 norm_c     = load_world_normal(pix, screen_dim, world_c, raw_d, cam_pos_ws);
    int    step       = max(int(params.spatial_step), 1);

    float4 sum_val = center * atrous_kernel_weight(0, 0);
    float  sum_w   = atrous_kernel_weight(0, 0);

    for (int dy = -2; dy <= 2; ++dy) {
        for (int dx = -2; dx <= 2; ++dx) {
            if (dx == 0 && dy == 0) {
                continue;
            }
            int2  sp  = clamp(pix + int2(dx, dy) * step, int2(0), int2(screen_dim) - 1);
            float s_d = depth_tex.Load(int3(sp, 0));
            if (s_d >= 0.99999 || s_d <= 0.0) {
                continue;
            }

            float3 world_s = ssgi_reconstruct_world_pos(sp, s_d, params);
            float3 norm_s  = load_world_normal(sp, screen_dim, world_s, s_d, cam_pos_ws);

            // Plane-distance + normal edge stopping prevents smearing across corners and edges
            float plane_dist = abs(dot(world_s - world_c, norm_c));
            float wz         = exp(-plane_dist / max(0.04 * z_c, 0.015));
            float wn         = edge_stopping_normal(norm_c, norm_s, 64.0);
            float wk         = atrous_kernel_weight(dx, dy);
            float w          = wz * wn * wk;

            sum_val += accum_ssgi.Load(int3(sp, 0)) * w;
            sum_w   += w;
        }
    }

    rw_filtered_ssgi[tid.xy] = sum_val / max(sum_w, 1e-5);
}
