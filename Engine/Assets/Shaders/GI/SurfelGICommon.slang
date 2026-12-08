module SurfelGICommon;

public static const uint SURFEL_HASH_BUCKETS = 65536u;
public static const uint SURFEL_BUCKET_SLOTS = 64u;
public static const uint SURFEL_INVALID_ID    = 0xFFFFFFFFu;

/**
 * @brief Shared uniform parameters for Surfel GI passes.
 *        Matches `lyra::SurfelGIUniform` in `SurfelGIPass.cpp`.
 */
public struct SurfelGIParams
{
    public float4x4 inv_view_proj;
    public float4x4 view_proj;
    public float4   camera_pos_max_dist; // xyz = camera_pos, w = max_ray_distance
    public float4   sun_dir_intensity;   // xyz = dir toward light, w = scaled intensity
    public float4   sun_color_ambient;   // rgb = sun color, w = ambient intensity
    public float4   ambient_color_time;  // rgb = ambient color, w = time
    public float2   screen_res;
    public uint     max_surfels;
    public float    surfel_radius;
    public float    cell_size;
    public uint     rays_per_surfel;
    public float    temporal_blend;
    public float    indirect_intensity;
    public uint     proxy_count;
    public uint     frame_index;
    public uint     use_ray_tracing;
    public uint     _pad0;
};

/**
 * @brief World-space surfel record (64 bytes, 16-byte aligned).
 *        Matches `lyra::GPUSurfel` in `SurfelGIPass.cpp`.
 */
public struct GPUSurfel
{
    public float4 pos_radius;       // xyz = world pos, w = radius
    public float4 normal_frame;     // xyz = world normal, w = asfloat(last_used_frame)
    public float4 irradiance_count; // rgb = filtered indirect irradiance, w = sample weight
    public float4 albedo_valid;     // rgb = surface radiance/albedo proxy, w = valid (> 0)
};

/**
 * @brief Compact world-space proxy AABB for fallback surfel raymarching when TLAS is unavailable.
 */
public struct GPUSurfelProxy
{
    public float4 aabb_min_pad;
    public float4 aabb_max_pad;
    public float4 albedo_pad;
    public float4 emissive_pad;
};

public uint surfel_hash_cell(int3 cell)
{
    uint h = uint(cell.x) * 73856093u ^ uint(cell.y) * 19349663u ^ uint(cell.z) * 83492791u;
    h ^= h >> 16u;
    h *= 0x7feb352du;
    h ^= h >> 15u;
    return h & (SURFEL_HASH_BUCKETS - 1u);
}

public int3 world_to_surfel_cell(float3 world_pos, float cell_size)
{
    return int3(floor(world_pos / max(cell_size, 0.05)));
}

public float2 surfel_oct_rand(uint seed)
{
    uint s0 = seed * 747796405u + 2891336453u;
    uint s1 = (s0 ^ (s0 >> 13u)) * 1274126177u;
    float u = float(s0 & 0xFFFFu) / 65536.0;
    float v = float(s1 & 0xFFFFu) / 65536.0;
    return float2(u, v);
}
