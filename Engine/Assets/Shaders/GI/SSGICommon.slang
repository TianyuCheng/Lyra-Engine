module SSGICommon;

import Common.Constants;

/**
 * @brief Shared uniform parameters for GTAO + Screen-Space GI passes.
 */
public struct SSGIParams
{
    public float4x4 inv_view_proj;
    public float4x4 view_proj;
    public float4x4 prev_view_proj;
    public float4x4 view_matrix;

    public float2 screen_res;
    public float2 inv_screen_res;
    public float2 proj_scale;
    public float  near_plane;
    public float  far_plane;

    public float radius;
    public float thickness;
    public float ao_intensity;
    public float indirect_intensity;

    public float temporal_blend;
    public uint  num_directions;
    public uint  num_steps;
    public uint  frame_index;

    public uint has_motion_vectors;
    public uint has_normal_tex;
    public uint has_albedo_tex;
    public uint has_history;

    public uint debug_mode;
    public uint spatial_step;
    public uint _pad0;
    public uint _pad1;
};

/**
 * @brief Extracts world-space camera position from a rigid view matrix (row-vector convention).
 */
public float3 ssgi_camera_world_pos(float4x4 view_matrix)
{
    return float3(
        -dot(view_matrix[3].xyz, float3(view_matrix[0][0], view_matrix[1][0], view_matrix[2][0])),
        -dot(view_matrix[3].xyz, float3(view_matrix[0][1], view_matrix[1][1], view_matrix[2][1])),
        -dot(view_matrix[3].xyz, float3(view_matrix[0][2], view_matrix[1][2], view_matrix[2][2])));
}

/**
 * @brief Multi-bounce ambient occlusion approximation (Jimenez et al. 2016) that preserves
 *        color saturation in crevices instead of crushing corners to muddy black.
 */
public float3 ssgi_gtao_multi_bounce(float ao, float3 albedo)
{
    float3 a =  2.0404 * albedo - 0.3324;
    float3 b = -4.7951 * albedo + 0.6417;
    float3 c =  2.7552 * albedo + 0.6903;
    return max(float3(ao), ((ao * a + b) * ao + c) * ao);
}

/**
 * @brief Interleaved gradient noise (Jimenez 2014) for low-discrepancy per-pixel dithering.
 */
public float ssgi_ign(int2 pix, uint frame_index)
{
    float2 p = float2(pix) + 5.588238 * float(frame_index & 63u);
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

/**
 * @brief Fast 32-bit PCG hash returning a uniform float in [0, 1).
 */
public float ssgi_hash(uint seed)
{
    uint state = seed * 747796405u + 2891336453u;
    uint word  = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return float((word >> 22u) ^ word) * (1.0 / 4294967296.0);
}

/**
 * @brief Reconstructs world-space position from pixel coordinates and raw depth [0, 1].
 */
public float3 ssgi_reconstruct_world_pos(int2 pix, float raw_depth, SSGIParams params)
{
    float2 uv      = (float2(pix) + 0.5) * params.inv_screen_res;
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    return world_h.xyz / max(abs(world_h.w), 1e-6);
}

/**
 * @brief Reconstructs world-space position from normalized UV and raw depth [0, 1].
 */
public float3 ssgi_reconstruct_world_pos_uv(float2 uv, float raw_depth, SSGIParams params)
{
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    return world_h.xyz / max(abs(world_h.w), 1e-6);
}

/**
 * @brief Reconstructs a clean world-space normal from depth derivatives using minimum-discontinuity finite differences.
 */
public float3 ssgi_reconstruct_world_normal(
    int2             pix,
    uint2            screen_dim,
    Texture2D<float> depth_tex,
    float3           world_p,
    float            raw_depth,
    float3           view_dir,
    SSGIParams       params)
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

    float3 ph = (dh < 0.99999 && dh > 0.0) ? ssgi_reconstruct_world_pos(px_h, dh, params) : world_p;
    float3 pv = (dv < 0.99999 && dv > 0.0) ? ssgi_reconstruct_world_pos(px_v, dv, params) : world_p;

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
