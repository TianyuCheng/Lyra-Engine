module DDGICommon;

import Common.RayTracing;

public static const uint DDGI_IRR_INTERIOR  = 6u;
public static const uint DDGI_IRR_TEXELS    = 8u;
public static const uint DDGI_DIST_INTERIOR = 14u;
public static const uint DDGI_DIST_TEXELS   = 16u;

public static const float DDGI_PROBE_INACTIVE        = 0.0;
public static const float DDGI_PROBE_ACTIVE          = 1.0;
public static const float DDGI_PROBE_NEWLY_ALLOCATED = 2.0;

/**
 * @brief Shared uniform parameters for DDGI passes.
 *        Matches `lyra::DDGIUniform` in `DDGIPass.cpp`.
 */
public struct DDGIParams
{
    public float4x4 inv_view_proj;
    public float4x4 view_proj;
    public float4   camera_pos_max_dist;   // xyz = camera_pos, w = max_ray_distance
    public float4   volume_origin_spacing; // xyz = world-space logical grid origin, w = probe_spacing
    public int4     probe_counts_rays;     // xyz = probe grid counts, w = rays_per_probe
    public int4     scroll_offset_frame;   // xyz = toroidal scroll offset, w = frame_index
    public int4     scroll_delta_count;    // xyz = scroll delta since last frame, w = total probe count
    public float4   sun_dir_intensity;     // xyz = dir toward light, w = scaled intensity
    public float4   sun_color_hysteresis;  // rgb = sun color, w = hysteresis
    public float4   ambient_color_bias;    // rgb = ambient color, w = normal_bias
    public float2   screen_res;
    public float    indirect_intensity;
    public float    chebyshev_bias;
    public float    irradiance_gamma;
    public uint     flags;                 // bit 0: relocate, bit 1: classify, bit 2: reset_history
    public float2   _pad0;
};

/**
 * @brief Per-probe relocation offset and classification state (16 bytes).
 */
public struct DDGIProbeState
{
    public float4 offset_state; // xyz = world offset inside cell, w = DDGI_PROBE_* state
};

public int3 ddgi_probe_index_to_grid(uint idx, int3 counts)
{
    int stride_y = counts.x * counts.z;
    int y        = int(idx) / max(stride_y, 1);
    int rem      = int(idx) - y * stride_y;
    int z        = rem / max(counts.x, 1);
    int x        = rem - z * counts.x;
    return int3(x, y, z);
}

public uint ddgi_grid_to_probe_index(int3 g, int3 counts)
{
    return uint((g.y * counts.z + g.z) * counts.x + g.x);
}

public int3 ddgi_wrap_grid(int3 g, int3 counts)
{
    return ((g % counts) + counts) % counts;
}

public int3 ddgi_toroidal_to_logical(int3 phys, int3 scroll, int3 counts)
{
    return ddgi_wrap_grid(phys - scroll, counts);
}

public int3 ddgi_logical_to_toroidal(int3 logical, int3 scroll, int3 counts)
{
    return ddgi_wrap_grid(logical + scroll, counts);
}

public float3 ddgi_probe_world_pos(int3 logical_grid, float3 origin, float spacing, float3 offset)
{
    return origin + float3(logical_grid) * spacing + offset;
}

public uint2 ddgi_probe_atlas_origin(uint phys_probe_idx, int3 counts, uint texels_per_probe)
{
    uint cols = uint(max(counts.x * counts.z, 1));
    uint col  = phys_probe_idx % cols;
    uint row  = phys_probe_idx / cols;
    return uint2(col * texels_per_probe, row * texels_per_probe);
}

public float2 ddgi_oct_uv_from_dir(float3 dir)
{
    return encode_octahedral(normalize(dir)) * 0.5 + 0.5;
}

public float3 ddgi_dir_from_oct_uv(float2 uv)
{
    return decode_octahedral(uv * 2.0 - 1.0);
}

public float3 ddgi_fibonacci_sphere_dir(uint ray_idx, uint ray_count, uint frame_index)
{
    float n       = float(max(ray_count, 1u));
    float golden  = 2.399963229728653; // pi * (3 - sqrt(5))
    float cos_t   = 1.0 - (2.0 * (float(ray_idx) + 0.5)) / n;
    float sin_t   = sqrt(max(0.0, 1.0 - cos_t * cos_t));
    float phi     = golden * float(ray_idx);

    float3 d = float3(cos(phi) * sin_t, cos_t, sin(phi) * sin_t);

    // Per-frame golden-ratio yaw + pitch rotation to decorrelate probe rays temporally
    float yaw   = fract(float(frame_index) * 0.61803398875) * 6.28318530718;
    float pitch = fract(float(frame_index) * 0.38196601125) * 3.14159265359;

    float cy = cos(yaw);
    float sy = sin(yaw);
    float cp = cos(pitch);
    float sp = sin(pitch);

    float3 d1 = float3(d.x * cy - d.z * sy, d.y, d.x * sy + d.z * cy);
    return normalize(float3(d1.x, d1.y * cp - d1.z * sp, d1.y * sp + d1.z * cp));
}

public float2 ddgi_atlas_uv_for_dir(
    uint   phys_probe_idx,
    int3   counts,
    uint   interior_texels,
    uint   total_texels,
    float2 atlas_inv_size,
    float3 dir)
{
    uint2  origin_px = ddgi_probe_atlas_origin(phys_probe_idx, counts, total_texels);
    float2 oct_uv    = ddgi_oct_uv_from_dir(dir);
    float2 local_px  = 1.0 + oct_uv * float(interior_texels);
    return (float2(origin_px) + local_px) * atlas_inv_size;
}

/**
 * @brief Evaluates trilinearly-interpolated DDGI irradiance at a world-space surface point.
 */
public float3 ddgi_sample_irradiance(
    Texture2D<float4>                irr_atlas,
    Texture2D<float2>                dist_atlas,
    StructuredBuffer<DDGIProbeState> probe_states,
    SamplerState                     linear_sampler,
    float3                           world_pos,
    float3                           normal,
    float3                           view_dir,
    DDGIParams                       p)
{
    float  spacing = max(p.volume_origin_spacing.w, 0.05);
    int3   counts  = p.probe_counts_rays.xyz;
    int3   scroll  = p.scroll_offset_frame.xyz;
    float3 bias    = (normal * 0.2 + view_dir * 0.8) * p.ambient_color_bias.w;
    float3 biased  = world_pos + bias;

    float3 rel      = (biased - p.volume_origin_spacing.xyz) / spacing;
    int3   base_g   = clamp(int3(floor(rel)), int3(0), counts - int3(2));
    float3 alpha    = clamp(rel - float3(base_g), float3(0.0), float3(1.0));

    uint   cols          = uint(max(counts.x * counts.z, 1));
    uint   rows          = uint(max(counts.y, 1));
    float2 irr_inv_size  = 1.0 / float2(float(cols * DDGI_IRR_TEXELS), float(rows * DDGI_IRR_TEXELS));
    float2 dist_inv_size = 1.0 / float2(float(cols * DDGI_DIST_TEXELS), float(rows * DDGI_DIST_TEXELS));

    float3 irr_sum = float3(0.0);
    float  w_sum   = 0.0;

    for (int i = 0; i < 8; ++i) {
        int3   offset_g  = int3(i & 1, (i >> 1) & 1, (i >> 2) & 1);
        int3   logical_g = clamp(base_g + offset_g, int3(0), counts - int3(1));
        int3   phys_g    = ddgi_logical_to_toroidal(logical_g, scroll, counts);
        uint   phys_idx  = ddgi_grid_to_probe_index(phys_g, counts);

        DDGIProbeState st = probe_states[phys_idx];
        if ((p.flags & 2u) != 0u && st.offset_state.w < 0.5) {
            continue;
        }

        float3 probe_pos     = ddgi_probe_world_pos(logical_g, p.volume_origin_spacing.xyz, spacing, st.offset_state.xyz);
        float3 to_probe      = probe_pos - biased;
        float  dist_to_probe = length(to_probe);
        float3 dir_to_probe  = dist_to_probe > 1e-4 ? (to_probe / dist_to_probe) : normal;

        // Trilinear weight
        float3 trilinear = lerp(1.0 - alpha, alpha, float3(offset_g));
        float  weight    = max(trilinear.x * trilinear.y * trilinear.z, 0.0);

        // Smooth backface wrap weight
        float wrap = (dot(dir_to_probe, normal) + 1.0) * 0.5;
        weight *= (wrap * wrap) + 0.2;

        // Chebyshev visibility test from Distance Atlas
        float2 dist_uv      = ddgi_atlas_uv_for_dir(phys_idx, counts, DDGI_DIST_INTERIOR, DDGI_DIST_TEXELS, dist_inv_size, -dir_to_probe);
        float2 dist_moments = dist_atlas.SampleLevel(linear_sampler, dist_uv, 0.0).rg;
        float  mean_dist    = dist_moments.x;
        if (dist_to_probe > mean_dist) {
            float variance = max(dist_moments.y - mean_dist * mean_dist, 0.005);
            float diff     = dist_to_probe - mean_dist;
            float cheb     = variance / (variance + diff * diff + max(p.chebyshev_bias, 1e-4));
            cheb           = cheb * cheb * cheb;
            weight *= max(cheb, 0.02);
        }

        weight = max(weight, 1e-5);

        float2 irr_uv    = ddgi_atlas_uv_for_dir(phys_idx, counts, DDGI_IRR_INTERIOR, DDGI_IRR_TEXELS, irr_inv_size, normal);
        float3 probe_irr = irr_atlas.SampleLevel(linear_sampler, irr_uv, 0.0).rgb;
        probe_irr        = pow(max(probe_irr, float3(0.0)), float3(max(p.irradiance_gamma, 1.0)));

        irr_sum += probe_irr * weight;
        w_sum   += weight;
    }

    if (w_sum <= 1e-6) {
        return float3(0.0);
    }
    return irr_sum / w_sum;
}
