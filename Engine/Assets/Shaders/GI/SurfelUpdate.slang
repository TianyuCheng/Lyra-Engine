import lyra;
import Common.RayTracing;
import GI.SurfelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SurfelGIParams> params;
[[lyra::binding(1, 0)]]
RaytracingAccelerationStructure scene_tlas;
[[lyra::binding(2, 0)]]
StructuredBuffer<GPUSurfel>    surfels_in;
[[lyra::binding(3, 0)]]
RWStructuredBuffer<uint>       counters;
[[lyra::binding(4, 0)]]
StructuredBuffer<uint>         hash_table;
[[lyra::binding(5, 0)]]
Texture2D<float4>              color_tex;
[[lyra::binding(6, 0)]]
Texture2D<float>               depth_tex;
[[lyra::binding(7, 0)]]
RWTexture2D<float2>            rw_occlusion_atlas;
[[lyra::binding(8, 0)]]
RWStructuredBuffer<uint>       free_list;
[[lyra::binding(9, 0)]]
RWStructuredBuffer<GPUSurfel>  surfels_out;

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
                    GPUSurfel other = surfels_in[sid];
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

    GPUSurfel s = surfels_in[tid.x];
    if (s.albedo_valid.w <= 0.0) {
        surfels_out[tid.x] = s;
        return;
    }

    // Refresh last-used frame when surfel is in view & within active range; otherwise recycle stale surfels
    float3 cam_pos  = params.camera_pos_max_dist.xyz;
    float  max_dist = params.camera_pos_max_dist.w;
    float  cam_dist = length(s.pos_radius.xyz - cam_pos);
    float4 clip_p   = mul(float4(s.pos_radius.xyz, 1.0), params.view_proj);
    bool   in_view  = false;
    if (clip_p.w > 0.05 && cam_dist <= max_dist * 1.5) {
        float3 ndc = clip_p.xyz / clip_p.w;
        in_view    = all(abs(ndc.xy) <= float2(1.05)) && ndc.z >= 0.0 && ndc.z <= 1.0;
    }
    if (in_view) {
        s.normal_frame.w = asfloat(params.frame_index);
    } else {
        uint last_frame = asuint(s.normal_frame.w);
        uint age        = (params.frame_index >= last_frame) ? (params.frame_index - last_frame) : 0u;
        if (age > 120u || cam_dist > max_dist * 2.5) {
            s.albedo_valid.w   = 0.0;
            s.irradiance_count = float4(0.0);
            surfels_out[tid.x] = s;
            uint free_slot;
            InterlockedAdd(counters[1], 1u, free_slot);
            if (free_slot < params.max_surfels) {
                free_list[free_slot] = tid.x;
            }
            return;
        }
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

    float max_occ_dist = max(s.pos_radius.w * 3.0, params.cell_size * 2.0);
    float3 texel_dirs[16];
    float  occ_d[16];
    float  occ_d2[16];
    float  occ_w[16];
    for (uint ty = 0u; ty < SURFEL_OCC_INTERIOR; ++ty) {
        for (uint tx = 0u; tx < SURFEL_OCC_INTERIOR; ++tx) {
            uint   k      = ty * SURFEL_OCC_INTERIOR + tx;
            float2 oct_uv = (float2(tx, ty) + 0.5) / float(SURFEL_OCC_INTERIOR);
            texel_dirs[k] = decode_octahedral(oct_uv * 2.0 - 1.0);
            occ_d[k]      = 0.0;
            occ_d2[k]     = 0.0;
            occ_w[k]      = 0.0;
        }
    }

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

        float hit_t = max_occ_dist;
        if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
            float  raw_t   = q.CommittedRayT();
            float3 hit_pos = origin + dir * raw_t;
            irr_sum       += lookup_hit_radiance(hit_pos, dir);
            hit_t          = min(raw_t, max_occ_dist);
        }

        for (uint k = 0u; k < 16u; ++k) {
            float dw = pow(max(dot(texel_dirs[k], dir), 0.0), 12.0);
            if (dw > 1e-5) {
                occ_d[k]  += hit_t * dw;
                occ_d2[k] += (hit_t * hit_t) * dw;
                occ_w[k]  += dw;
            }
        }
    }

    float3 new_irr = irr_sum / float(ray_count);
    float  prev_w  = s.irradiance_count.w;
    float  blend   = 0.0;
    if (prev_w > 0.0) {
        float max_blend = (prev_w < 3.0) ? min(params.temporal_blend, 0.45) : params.temporal_blend;
        blend           = clamp(max_blend, 0.0, 0.98);
        new_irr         = lerp(new_irr, s.irradiance_count.rgb, blend);
    }

    // Update 6x6 guided occlusion atlas (4x4 interior + 1-texel octahedral border)
    uint2  occ_origin = surfel_occ_atlas_origin(tid.x);
    float2 occ_grid[6][6];
    for (uint ty = 0u; ty < SURFEL_OCC_INTERIOR; ++ty) {
        for (uint tx = 0u; tx < SURFEL_OCC_INTERIOR; ++tx) {
            uint   k     = ty * SURFEL_OCC_INTERIOR + tx;
            float2 new_m = occ_w[k] > 1e-5 ? float2(occ_d[k] / occ_w[k], occ_d2[k] / occ_w[k])
                                           : float2(max_occ_dist, max_occ_dist * max_occ_dist);
            if (prev_w > 0.0 && blend > 0.0) {
                float2 prev_m = rw_occlusion_atlas[occ_origin + uint2(tx + 1u, ty + 1u)].rg;
                new_m         = lerp(new_m, prev_m, blend);
            }
            occ_grid[ty + 1u][tx + 1u] = new_m;
        }
    }
    for (uint gy = 0u; gy < SURFEL_OCC_TEXELS; ++gy) {
        for (uint gx = 0u; gx < SURFEL_OCC_TEXELS; ++gx) {
            bool is_int = (gx >= 1u && gx <= SURFEL_OCC_INTERIOR && gy >= 1u && gy <= SURFEL_OCC_INTERIOR);
            if (!is_int) {
                bool left   = (gx == 0u);
                bool right  = (gx == SURFEL_OCC_TEXELS - 1u);
                bool top    = (gy == 0u);
                bool bottom = (gy == SURFEL_OCC_TEXELS - 1u);
                uint sx     = gx;
                uint sy     = gy;
                if ((left || right) && (top || bottom)) {
                    sx = left ? SURFEL_OCC_INTERIOR : 1u;
                    sy = top ? SURFEL_OCC_INTERIOR : 1u;
                } else if (left || right) {
                    sx = left ? 1u : SURFEL_OCC_INTERIOR;
                    sy = (SURFEL_OCC_TEXELS - 1u) - gy;
                } else {
                    sx = (SURFEL_OCC_TEXELS - 1u) - gx;
                    sy = top ? 1u : SURFEL_OCC_INTERIOR;
                }
                occ_grid[gy][gx] = occ_grid[sy][sx];
            }
            rw_occlusion_atlas[occ_origin + uint2(gx, gy)] = occ_grid[gy][gx];
        }
    }

    s.irradiance_count = float4(new_irr, min(prev_w + 1.0, 64.0));
    surfels_out[tid.x] = s;
}
