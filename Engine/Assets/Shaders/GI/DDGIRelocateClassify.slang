import lyra;
import GI.DDGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<DDGIParams>         params;
[[lyra::binding(1, 0)]]
StructuredBuffer<float4>           ray_buffer;
[[lyra::binding(2, 0)]]
RWStructuredBuffer<DDGIProbeState> probe_states;

[shader("compute")]
[numthreads(64, 1, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint phys_idx    = tid.x;
    uint probe_count = uint(max(params.scroll_delta_count.w, 0));
    if (phys_idx >= probe_count) {
        return;
    }

    int3           counts = params.probe_counts_rays.xyz;
    int3           scroll = params.scroll_offset_frame.xyz;
    int3           delta  = params.scroll_delta_count.xyz;
    int3           phys_g = ddgi_probe_index_to_grid(phys_idx, counts);
    int3           log_g  = ddgi_toroidal_to_logical(phys_g, scroll, counts);
    DDGIProbeState st     = probe_states[phys_idx];

    // Check if toroidal scrolling wrapped this physical slot onto a newly entered slice
    bool scrolled_new =
        (delta.x > 0 && log_g.x >= counts.x - delta.x) || (delta.x < 0 && log_g.x < -delta.x) ||
        (delta.y > 0 && log_g.y >= counts.y - delta.y) || (delta.y < 0 && log_g.y < -delta.y) ||
        (delta.z > 0 && log_g.z >= counts.z - delta.z) || (delta.z < 0 && log_g.z < -delta.z);

    if ((params.flags & 4u) != 0u || scrolled_new) {
        probe_states[phys_idx].offset_state = float4(0.0, 0.0, 0.0, DDGI_PROBE_NEWLY_ALLOCATED);
        return;
    }

    uint  rays_per_probe = uint(max(params.probe_counts_rays.w, 1));
    uint  base_ray       = phys_idx * rays_per_probe;
    float spacing        = max(params.volume_origin_spacing.w, 0.05);
    float max_offset     = spacing * 0.45;

    uint  backface_count    = 0u;
    uint  close_front_count = 0u;
    float closest_back_t    = 1e9;
    float closest_front_t   = 1e9;
    float farthest_front_t  = 0.0;
    uint  closest_back_r    = 0u;
    uint  closest_front_r   = 0u;
    uint  farthest_front_r  = 0u;

    for (uint r = 0u; r < rays_per_probe; ++r) {
        float t = ray_buffer[base_ray + r].w;
        if (t < 0.0) {
            float bt = -t * 5.0; // undo -0.2 * hit_t encoding
            backface_count++;
            if (bt < closest_back_t) {
                closest_back_t = bt;
                closest_back_r = r;
            }
        } else {
            if (t < spacing * 1.75) {
                close_front_count++;
            }
            if (t < closest_front_t) {
                closest_front_t = t;
                closest_front_r = r;
            }
            if (t > farthest_front_t) {
                farthest_front_t = t;
                farthest_front_r = r;
            }
        }
    }

    float3 offset = st.offset_state.xyz;
    float  state  = DDGI_PROBE_ACTIVE;

    // Phase 2: Probe Relocation
    if ((params.flags & 1u) != 0u) {
        uint  frame_idx = uint(params.scroll_offset_frame.w);
        float back_frac = float(backface_count) / float(rays_per_probe);
        if (back_frac > 0.25) {
            float3 back_dir = ddgi_fibonacci_sphere_dir(closest_back_r, rays_per_probe, frame_idx);
            float3 far_dir  = ddgi_fibonacci_sphere_dir(farthest_front_r, rays_per_probe, frame_idx);
            float3 step     = (farthest_front_t > 0.5) ? far_dir * 0.15 : -back_dir * 0.15;
            offset += step * spacing;
        } else if (closest_front_t < spacing * 0.18) {
            float3 front_dir = ddgi_fibonacci_sphere_dir(closest_front_r, rays_per_probe, frame_idx);
            offset -= front_dir * (spacing * 0.12);
        }

        float off_len = length(offset);
        if (off_len > max_offset) {
            offset *= max_offset / off_len;
        }
    }

    // Phase 2: Probe Classification (skip probes trapped deep inside geometry)
    if ((params.flags & 2u) != 0u) {
        float back_frac = float(backface_count) / float(rays_per_probe);
        if (back_frac > 0.65 && close_front_count == 0u) {
            state = DDGI_PROBE_INACTIVE;
        }
    }

    probe_states[phys_idx].offset_state = float4(offset, state);
}
