import lyra;
import GI.DDGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<DDGIParams>       params;
[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure  scene_tlas;
[[lyra::binding(2, 0)]]
StructuredBuffer<DDGIProbeState> probe_states;
[[lyra::binding(3, 0)]]
Texture2D<float4>                irr_atlas;
[[lyra::binding(4, 0)]]
Texture2D<float2>                dist_atlas;
[[lyra::binding(5, 0)]]
SamplerState                     linear_sampler;
[[lyra::binding(6, 0)]]
Texture2D<float4>                color_tex;
[[lyra::binding(7, 0)]]
Texture2D<float>                 depth_tex;
[[lyra::binding(8, 0)]]
RWStructuredBuffer<float4>       ray_buffer;

float3 clamp_hdr_hue(float3 c, float max_val)
{
    float m = max(c.r, max(c.g, c.b));
    return (m > max_val) ? (c * (max_val / m)) : c;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint rays_per_probe = uint(max(params.probe_counts_rays.w, 1));
    uint probe_count    = uint(max(params.scroll_delta_count.w, 0));
    uint total_rays     = probe_count * rays_per_probe;
    if (tid.x >= total_rays) {
        return;
    }

    uint phys_idx = tid.x / rays_per_probe;
    uint ray_idx  = tid.x - phys_idx * rays_per_probe;

    DDGIProbeState st = probe_states[phys_idx];
    if ((params.flags & 2u) != 0u && st.offset_state.w < 0.5) {
        ray_buffer[tid.x] = float4(0.0, 0.0, 0.0, params.camera_pos_max_dist.w);
        return;
    }

    int3   counts    = params.probe_counts_rays.xyz;
    int3   scroll    = params.scroll_offset_frame.xyz;
    int3   phys_g    = ddgi_probe_index_to_grid(phys_idx, counts);
    int3   logical_g = ddgi_toroidal_to_logical(phys_g, scroll, counts);
    float3 probe_pos = ddgi_probe_world_pos(logical_g, params.volume_origin_spacing.xyz, params.volume_origin_spacing.w, st.offset_state.xyz);

    float3 ray_dir = ddgi_fibonacci_sphere_dir(ray_idx, rays_per_probe, uint(params.scroll_offset_frame.w));
    float  max_t   = max(params.camera_pos_max_dist.w, 1.0);

    RayDesc ray;
    ray.Origin    = probe_pos;
    ray.Direction = ray_dir;
    ray.TMin      = 0.01;
    ray.TMax      = max_t;

    RayQuery<RAY_FLAG_NONE> q;
    q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFFu, ray);
    while (q.Proceed()) {
        if (q.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE) {
            q.CommitNonOpaqueTriangleHit();
        }
    }

    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT) {
        float3 sky = params.ambient_color_bias.rgb + params.sun_color_hysteresis.rgb * (0.04 * params.sun_dir_intensity.w);
        ray_buffer[tid.x] = float4(clamp_hdr_hue(sky, 8.0), max_t);
        return;
    }

    float hit_t = q.CommittedRayT();
    // Backface hit: signal relocation & classification without injecting radiance
    if (!q.CommittedTriangleFrontFace()) {
        ray_buffer[tid.x] = float4(0.0, 0.0, 0.0, -0.2 * hit_t);
        return;
    }

    float3 hit_pos = probe_pos + ray_dir * hit_t;
    float3 hit_n   = -ray_dir;

    // Multi-bounce indirect irradiance from previous frame's DDGI volume
    float3 multi_bounce = ddgi_sample_irradiance(
        irr_atlas,
        dist_atlas,
        probe_states,
        linear_sampler,
        hit_pos,
        hit_n,
        -ray_dir,
        params) * 0.85;

    // 1. Prefer exact screen-space direct radiance when hit point is visible in current G-buffer
    float3 radiance = float3(0.0);
    bool   screen_hit = false;
    float4 clip_p = mul(float4(hit_pos, 1.0), params.view_proj);
    if (clip_p.w > 0.05) {
        float3 ndc = clip_p.xyz / clip_p.w;
        float2 uv  = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (all(uv >= float2(0.0)) && all(uv <= float2(1.0)) && ndc.z > 0.0 && ndc.z < 1.0) {
            int2  pix       = int2(uv * params.screen_res);
            float raw_depth = depth_tex.Load(int3(pix, 0));
            if (raw_depth < 0.99999 && raw_depth > 0.0) {
                float2 ndc_s  = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
                float4 surf_h = mul(float4(ndc_s, raw_depth, 1.0), params.inv_view_proj);
                float3 surf_p = surf_h.xyz / max(abs(surf_h.w), 1e-6);
                if (length(surf_p - hit_pos) < max(params.volume_origin_spacing.w * 0.65, 0.35)) {
                    float3 screen_col = clamp_hdr_hue(color_tex.Load(int3(pix, 0)).rgb, 12.0);
                    radiance   = screen_col + multi_bounce;
                    screen_hit = true;
                }
            }
        }
    }

    // 2. Off-screen fallback: shadow ray toward primary directional light + ambient + multi-bounce
    if (!screen_hit) {
        float3 light_dir = normalize(params.sun_dir_intensity.xyz);
        float  ndotl     = max(dot(hit_n, light_dir), 0.0);
        float  vis       = 1.0;
        if (ndotl > 0.001) {
            RayDesc sray;
            sray.Origin    = hit_pos + hit_n * 0.02;
            sray.Direction = light_dir;
            sray.TMin      = 0.01;
            sray.TMax      = max_t;
            RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> sq;
            sq.TraceRayInline(scene_tlas, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES, 0xFFu, sray);
            while (sq.Proceed()) {
            }
            if (sq.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
                vis = 0.0;
            }
        }
        float3 direct_est = params.sun_color_hysteresis.rgb * (params.sun_dir_intensity.w * 0.25 * ndotl * vis)
                          + params.ambient_color_bias.rgb * 0.15;
        radiance = direct_est + multi_bounce;
    }

    ray_buffer[tid.x] = float4(clamp_hdr_hue(radiance, 12.0), hit_t);
}
