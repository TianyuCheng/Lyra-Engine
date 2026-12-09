import lyra;
import GI.DDGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<DDGIParams>       params;
[[lyra::binding(1, 0)]]
StructuredBuffer<DDGIProbeState> probe_states;
[[lyra::binding(2, 0)]]
StructuredBuffer<float4>         ray_buffer;
[[lyra::binding(3, 0)]]
RWTexture2D<float2>              rw_dist_atlas;

groupshared float2 gs_dist[16][16];

[shader("compute")]
[numthreads(16, 16, 1)]
void csmain(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    uint phys_idx    = gid.x;
    uint probe_count = uint(max(params.scroll_delta_count.w, 0));
    if (phys_idx >= probe_count) {
        return;
    }

    int3           counts         = params.probe_counts_rays.xyz;
    uint2          origin_px      = ddgi_probe_atlas_origin(phys_idx, counts, DDGI_DIST_TEXELS);
    DDGIProbeState st             = probe_states[phys_idx];
    uint           rays_per_probe = uint(max(params.probe_counts_rays.w, 1));
    bool           is_interior    = (gtid.x >= 1u && gtid.x <= DDGI_DIST_INTERIOR && gtid.y >= 1u && gtid.y <= DDGI_DIST_INTERIOR);
    float          max_dist       = max(params.volume_origin_spacing.w * 1.5, 0.25);

    if (is_interior) {
        float2 oct_uv    = (float2(gtid.xy - 1u) + 0.5) / float(DDGI_DIST_INTERIOR);
        float3 texel_dir = ddgi_dir_from_oct_uv(oct_uv);

        float  sum_d  = 0.0;
        float  sum_d2 = 0.0;
        float  w_sum  = 0.0;
        uint   base_ray = phys_idx * rays_per_probe;

        for (uint r = 0u; r < rays_per_probe; ++r) {
            float  hit_t   = min(abs(ray_buffer[base_ray + r].w), max_dist);
            float3 ray_dir = ddgi_fibonacci_sphere_dir(r, rays_per_probe, uint(params.scroll_offset_frame.w));
            float  w       = pow(max(dot(texel_dir, ray_dir), 0.0), 20.0);
            if (w > 1e-5) {
                sum_d  += hit_t * w;
                sum_d2 += (hit_t * hit_t) * w;
                w_sum  += w;
            }
        }

        float2 new_m  = w_sum > 1e-6 ? float2(sum_d / w_sum, sum_d2 / w_sum) : float2(max_dist, max_dist * max_dist);
        bool   reset  = (params.flags & 4u) != 0u || (st.offset_state.w > 1.5);
        float  hyst   = clamp(params.sun_color_hysteresis.w, 0.0, 0.99);
        float2 result = new_m;
        if (!reset && hyst > 0.0) {
            float2 prev_m = rw_dist_atlas[origin_px + gtid.xy].rg;
            result        = lerp(new_m, prev_m, hyst);
        }

        gs_dist[gtid.y][gtid.x] = result;
    } else {
        gs_dist[gtid.y][gtid.x] = float2(max_dist, max_dist * max_dist);
    }

    GroupMemoryBarrierWithGroupSync();

    uint2 src = gtid.xy;
    if (!is_interior) {
        bool left   = (gtid.x == 0u);
        bool right  = (gtid.x == DDGI_DIST_TEXELS - 1u);
        bool top    = (gtid.y == 0u);
        bool bottom = (gtid.y == DDGI_DIST_TEXELS - 1u);

        if ((left || right) && (top || bottom)) {
            src.x = left ? DDGI_DIST_INTERIOR : 1u;
            src.y = top ? DDGI_DIST_INTERIOR : 1u;
        } else if (left || right) {
            src.x = left ? 1u : DDGI_DIST_INTERIOR;
            src.y = (DDGI_DIST_TEXELS - 1u) - gtid.y;
        } else {
            src.x = (DDGI_DIST_TEXELS - 1u) - gtid.x;
            src.y = top ? 1u : DDGI_DIST_INTERIOR;
        }
    }

    rw_dist_atlas[origin_px + gtid.xy] = gs_dist[src.y][src.x];
}
