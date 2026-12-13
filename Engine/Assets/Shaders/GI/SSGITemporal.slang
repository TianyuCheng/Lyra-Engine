import lyra;
import Common.Denoising;
import GI.SSGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SSGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>          raw_ssgi;
[[lyra::binding(2, 0)]]
Texture2D<float>           depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float2>          motion_tex;
[[lyra::binding(4, 0)]]
Texture2D<float4>          history_ssgi;
[[lyra::binding(5, 0)]]
Texture2D<float>           prev_depth_tex;
[[lyra::binding(6, 0)]]
SamplerState               linear_sampler;
[[lyra::binding(7, 0)]]
RWTexture2D<float4>        rw_accum_ssgi;
[[lyra::binding(8, 0)]]
RWTexture2D<float>         rw_curr_depth;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    int2   pix     = int2(tid.xy);
    float4 current = raw_ssgi.Load(int3(pix, 0));
    float  raw_d   = depth_tex.Load(int3(pix, 0));
    rw_curr_depth[tid.xy] = raw_d;

    if (raw_d >= 0.99999 || raw_d <= 0.0 || params.has_history == 0u) {
        rw_accum_ssgi[tid.xy] = current;
        return;
    }

    float2 uv = (float2(pix) + 0.5) * params.inv_screen_res;
    float2 prev_uv;
    if (params.has_motion_vectors != 0u) {
        float2 mv = motion_tex.Load(int3(pix, 0));
        prev_uv   = uv - mv;
    } else {
        float3 world_pos = ssgi_reconstruct_world_pos(pix, raw_d, params);
        float4 prev_clip = mul(float4(world_pos, 1.0), params.prev_view_proj);
        float2 prev_ndc  = prev_clip.xy / max(abs(prev_clip.w), 1e-6);
        prev_uv          = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
    }

    if (any(prev_uv < 0.0) || any(prev_uv > 1.0)) {
        rw_accum_ssgi[tid.xy] = current;
        return;
    }

    float prev_d = prev_depth_tex.SampleLevel(linear_sampler, prev_uv, 0.0);
    if (prev_d >= 0.99999 || prev_d <= 0.0) {
        rw_accum_ssgi[tid.xy] = current;
        return;
    }

    // Compare view-space linear depth to detect disocclusion
    float3 curr_ws = ssgi_reconstruct_world_pos(pix, raw_d, params);
    float3 prev_ws = ssgi_reconstruct_world_pos_uv(prev_uv, prev_d, params);
    float  curr_z  = abs(mul(float4(curr_ws, 1.0), params.view_matrix).z);
    float  prev_z  = abs(mul(float4(prev_ws, 1.0), params.view_matrix).z);
    if (abs(curr_z - prev_z) / max(curr_z, 1e-3) > 0.08) {
        rw_accum_ssgi[tid.xy] = current;
        return;
    }

    // 3x3 neighborhood variance clipping to suppress ghosting while allowing smooth convergence
    float4 m1 = float4(0.0);
    float4 m2 = float4(0.0);
    for (int dy = -1; dy <= 1; ++dy) {
        for (int dx = -1; dx <= 1; ++dx) {
            int2   sp = clamp(pix + int2(dx, dy), int2(0), int2(screen_dim) - 1);
            float4 s  = raw_ssgi.Load(int3(sp, 0));
            m1 += s;
            m2 += s * s;
        }
    }
    float4 mean   = m1 / 9.0;
    float4 stddev = sqrt(max(m2 / 9.0 - mean * mean, float4(0.0)));
    float4 n_min  = mean - 2.0 * stddev;
    float4 n_max  = mean + 2.0 * stddev;

    float4 hist = clamp(history_ssgi.SampleLevel(linear_sampler, prev_uv, 0.0), n_min, n_max);
    rw_accum_ssgi[tid.xy] = lerp(current, hist, clamp(params.temporal_blend, 0.0, 0.98));
}
