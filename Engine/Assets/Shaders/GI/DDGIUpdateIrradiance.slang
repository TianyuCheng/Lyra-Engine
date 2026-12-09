import lyra;
import GI.DDGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<DDGIParams>       params;
[[lyra::binding(1, 0)]]
StructuredBuffer<DDGIProbeState> probe_states;
[[lyra::binding(2, 0)]]
StructuredBuffer<float4>         ray_buffer;
[[lyra::binding(3, 0)]]
RWTexture2D<float4>              rw_irr_atlas;

groupshared float4 gs_irr[8][8];

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    uint phys_idx    = gid.x;
    uint probe_count = uint(max(params.scroll_delta_count.w, 0));
    if (phys_idx >= probe_count) {
        return;
    }

    int3           counts         = params.probe_counts_rays.xyz;
    uint2          origin_px      = ddgi_probe_atlas_origin(phys_idx, counts, DDGI_IRR_TEXELS);
    DDGIProbeState st             = probe_states[phys_idx];
    uint           rays_per_probe = uint(max(params.probe_counts_rays.w, 1));
    bool           is_interior    = (gtid.x >= 1u && gtid.x <= DDGI_IRR_INTERIOR && gtid.y >= 1u && gtid.y <= DDGI_IRR_INTERIOR);

    float4 accum = float4(0.0);
    if (is_interior) {
        float2 oct_uv    = (float2(gtid.xy - 1u) + 0.5) / float(DDGI_IRR_INTERIOR);
        float3 texel_dir = ddgi_dir_from_oct_uv(oct_uv);

        uint base_ray = phys_idx * rays_per_probe;
        for (uint r = 0u; r < rays_per_probe; ++r) {
            float4 ray_data = ray_buffer[base_ray + r];
            if (ray_data.w < 0.0) {
                continue;
            }
            float3 ray_dir = ddgi_fibonacci_sphere_dir(r, rays_per_probe, uint(params.scroll_offset_frame.w));
            float  w       = max(dot(texel_dir, ray_dir), 0.0);
            if (w > 1e-4) {
                accum += float4(ray_data.rgb * w, w);
            }
        }

        float3 new_irr = accum.w > 1e-5 ? (accum.rgb / accum.w) : float3(0.0);
        float  inv_g   = 1.0 / max(params.irradiance_gamma, 1.0);
        new_irr        = pow(max(new_irr, float3(0.0)), float3(inv_g));

        bool   reset      = (params.flags & 4u) != 0u || (st.offset_state.w > 1.5);
        float  hysteresis = clamp(params.sun_color_hysteresis.w, 0.0, 0.99);
        float3 blended    = new_irr;
        if (!reset && hysteresis > 0.0) {
            float3 prev_irr = rw_irr_atlas[origin_px + gtid.xy].rgb;
            blended         = lerp(new_irr, prev_irr, hysteresis);
        }
        gs_irr[gtid.y][gtid.x] = float4(blended, 1.0);
    } else {
        gs_irr[gtid.y][gtid.x] = float4(0.0);
    }

    GroupMemoryBarrierWithGroupSync();

    // Copy 1-texel octahedral border (edges mirrored, corners opposite)
    uint2 src = gtid.xy;
    if (!is_interior) {
        bool left   = (gtid.x == 0u);
        bool right  = (gtid.x == DDGI_IRR_TEXELS - 1u);
        bool top    = (gtid.y == 0u);
        bool bottom = (gtid.y == DDGI_IRR_TEXELS - 1u);

        if ((left || right) && (top || bottom)) {
            src.x = left ? DDGI_IRR_INTERIOR : 1u;
            src.y = top ? DDGI_IRR_INTERIOR : 1u;
        } else if (left || right) {
            src.x = left ? 1u : DDGI_IRR_INTERIOR;
            src.y = (DDGI_IRR_TEXELS - 1u) - gtid.y;
        } else {
            src.x = (DDGI_IRR_TEXELS - 1u) - gtid.x;
            src.y = top ? 1u : DDGI_IRR_INTERIOR;
        }
    }

    rw_irr_atlas[origin_px + gtid.xy] = gs_irr[src.y][src.x];
}
