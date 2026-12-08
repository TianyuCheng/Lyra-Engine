import lyra;
import GI.SurfelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SurfelGIParams> params;
[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure scene_tlas;
[[lyra::binding(2, 0)]]
RWStructuredBuffer<GPUSurfel>  surfels;
[[lyra::binding(3, 0)]]
StructuredBuffer<uint>         counters;
[[lyra::binding(4, 0)]]
StructuredBuffer<uint>         hash_table;
[[lyra::binding(5, 0)]]
Texture2D<float4>              color_tex;
[[lyra::binding(6, 0)]]
Texture2D<float>               depth_tex;

float3 sample_cosine_hemisphere(float2 u, float3 n)
{
    float r   = sqrt(u.x);
    float phi = 6.2831853 * u.y;
    float x   = r * cos(phi);
    float z   = r * sin(phi);
    float y   = sqrt(max(0.0, 1.0 - u.x));

    float3 up      = abs(n.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, n));
    float3 bitan   = cross(n, tangent);
    return normalize(tangent * x + n * y + bitan * z);
}

float3 clamp_hdr_hue(float3 c, float max_val)
{
    float m = max(c.r, max(c.g, c.b));
    return (m > max_val) ? (c * (max_val / m)) : c;
}

float3 lookup_hit_radiance(float3 hit_pos, float3 ray_dir)
{
    // Lookup multi-bounce indirect irradiance across 2x2x2 cells (eliminates cell-boundary misses)
    int3   base_cell = int3(floor(hit_pos / max(params.cell_size, 0.05) - 0.5));
    float3 direct_fb = float3(0.0);
    float3 bounce_fb = float3(0.0);
    float  w_sum     = 0.0;
    for (int dz = 0; dz <= 1; ++dz) {
        for (int dy = 0; dy <= 1; ++dy) {
            for (int dx = 0; dx <= 1; ++dx) {
                uint h = surfel_hash_cell(base_cell + int3(dx, dy, dz));
                for (uint slot = 0u; slot < SURFEL_BUCKET_SLOTS; ++slot) {
                    uint sid = hash_table[h * SURFEL_BUCKET_SLOTS + slot];
                    if (sid == SURFEL_INVALID_ID) {
                        break;
                    }
                    GPUSurfel other = surfels[sid];
                    float     dist  = length(hit_pos - other.pos_radius.xyz);
                    if (dist < other.pos_radius.w * 2.0 && dot(ray_dir, other.normal_frame.xyz) < 0.25) {
                        float w = 1.0 - dist / max(other.pos_radius.w * 2.0, 1e-4);
                        direct_fb += clamp_hdr_hue(other.albedo_valid.rgb, 12.0) * w;
                        bounce_fb += clamp_hdr_hue(other.irradiance_count.rgb, 8.0) * w;
                        w_sum     += w;
                    }
                }
            }
        }
    }
    float3 multi_bounce = w_sum > 1e-5 ? (bounce_fb / w_sum) * 0.90 : float3(0.0);

    // 1. Prefer exact screen-space direct radiance + surfel multi-bounce if visible in G-buffer
    float4 clip_p = mul(float4(hit_pos, 1.0), params.view_proj);
    if (clip_p.w > 0.05) {
        float3 ndc = clip_p.xyz / clip_p.w;
        float2 uv  = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
        if (all(uv >= float2(0.0)) && all(uv <= float2(1.0)) && ndc.z > 0.0 && ndc.z < 1.0) {
            int2  pix       = int2(uv * params.screen_res);
            float raw_depth = depth_tex.Load(int3(pix, 0));
            if (raw_depth < 0.99999) {
                float2 ndc_s  = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
                float4 surf_h = mul(float4(ndc_s, raw_depth, 1.0), params.inv_view_proj);
                float3 surf_p = surf_h.xyz / max(abs(surf_h.w), 1e-6);
                if (length(hit_pos - surf_p) < max(params.cell_size, 0.35)) {
                    return clamp_hdr_hue(color_tex.Load(int3(pix, 0)).rgb, 12.0) + multi_bounce;
                }
            }
        }
    }

    // 2. Fallback to world-space spatial hash direct + multi-bounce for off-screen triangle hits
    return (w_sum > 1e-5 ? (direct_fb / w_sum) : float3(0.0)) + multi_bounce;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint count = min(counters[0], params.max_surfels);
    if (tid.x >= count) {
        return;
    }

    GPUSurfel s = surfels[tid.x];
    if (s.albedo_valid.w <= 0.0) {
        return;
    }

    float3 origin = s.pos_radius.xyz + s.normal_frame.xyz * 0.02;
    float3 normal = s.normal_frame.xyz;

    uint   ray_count = clamp(params.rays_per_surfel, 1u, 64u);
    float3 irr_sum   = float3(0.0);

    uint3       qpos           = uint3(int3(round(s.pos_radius.xyz * 64.0)));
    uint        pos_seed       = (qpos.x * 73856093u) ^ (qpos.y * 19349663u) ^ (qpos.z * 83492791u);
    float       rot_offset     = (params.temporal_blend > 0.0)
                                     ? (surfel_oct_rand((pos_seed + params.frame_index * 2891336453u) | 1u).x * 6.2831853)
                                     : 0.0;
    const float k_golden_angle = 2.39996323;

    for (uint r = 0u; r < ray_count; ++r) {
        float2 u = float2(
            (float(r) + 0.5) / float(ray_count),
            frac((float(r) * k_golden_angle + rot_offset) / 6.2831853));
        float3 dir = sample_cosine_hemisphere(u, normal);

        RayDesc ray_desc;
        ray_desc.Origin    = origin;
        ray_desc.Direction = dir;
        ray_desc.TMin      = 0.02;
        ray_desc.TMax      = params.camera_pos_max_dist.w;

        RayQuery<RAY_FLAG_NONE> q;
        q.TraceRayInline(scene_tlas, RAY_FLAG_NONE, 0xFF, ray_desc);
        q.Proceed();

        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            float3 hit_pos = origin + dir * q.CommittedRayT();
            irr_sum       += lookup_hit_radiance(hit_pos, dir);
        }
    }

    float3 new_irr = irr_sum / float(ray_count);
    float  prev_w  = s.irradiance_count.w;
    if (prev_w > 0.0) {
        float max_blend = (prev_w < 3.0) ? min(params.temporal_blend, 0.45) : params.temporal_blend;
        float blend     = clamp(max_blend, 0.0, 0.98);
        new_irr         = lerp(new_irr, s.irradiance_count.rgb, blend);
    }

    s.irradiance_count = float4(new_irr, min(prev_w + 1.0, 64.0));
    surfels[tid.x]     = s;
}
