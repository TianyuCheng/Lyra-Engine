module Froxel;

/**
 * @file Froxel.slang
 * @brief Common frustum-aligned 3D grid (froxel) utilities for Forward+ light culling and volumetric rendering.
 */

import Common.Constants;
import Common.Culling;

// =============================================================================
// 1. Constants & Grid Parameters
// =============================================================================

public static const uint FROXEL_DEPTH_EXPONENTIAL = 0u;
public static const uint FROXEL_DEPTH_LINEAR      = 1u;

/**
 * @brief GPU parameter block describing a 3D froxel grid.
 * Matches `lyra::FroxelGridUniforms` in `<Lyra/Rendering/Froxel.h>` (48 bytes, 16-byte aligned).
 * Uses scalar `uint` fields instead of `uint3`/`uint2` so Metal (where `sizeof(uint3) == 16`),
 * SPIR-V, DXIL, and C++ all share the exact same 48-byte memory layout.
 */
public struct FroxelGridParams
{
    public float4 screen_and_planes;  // xy = screen_resolution, z = near_plane, w = far_plane
    public uint   grid_x;
    public uint   grid_y;
    public uint   grid_z;
    public uint   tile_size_x;
    public uint   tile_size_y;
    public uint   depth_distribution;
    public uint   pad0;
    public uint   pad1;

    public property float2 screen_resolution { get { return screen_and_planes.xy; } }
    public property float  near_plane        { get { return screen_and_planes.z; } }
    public property float  far_plane         { get { return screen_and_planes.w; } }
    public property uint3  grid_dim          { get { return uint3(grid_x, grid_y, grid_z); } }
    public property float2 tile_size         { get { return float2(float(tile_size_x), float(tile_size_y)); } }
    public property uint   total_froxels     { get { return grid_x * grid_y * grid_z; } }
};

/**
 * @brief Helper to construct `FroxelGridParams` from individual fields.
 */
public FroxelGridParams make_froxel_params(
    float2 screen_resolution,
    float  near_plane,
    float  far_plane,
    uint3  grid_dim,
    uint2  tile_size = uint2(16u, 16u),
    uint   depth_distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    FroxelGridParams p;
    p.screen_and_planes  = float4(screen_resolution, near_plane, far_plane);
    p.grid_x             = grid_dim.x;
    p.grid_y             = grid_dim.y;
    p.grid_z             = grid_dim.z;
    p.tile_size_x        = tile_size.x;
    p.tile_size_y        = tile_size.y;
    p.depth_distribution = depth_distribution;
    p.pad0               = 0u;
    p.pad1               = 0u;
    return p;
}

// =============================================================================
// 2. Indexing & Bounds Checks
// =============================================================================

/**
 * @brief Returns true if 3D froxel coordinate is within grid bounds.
 */
public bool is_valid_froxel_coord(uint3 coord, uint3 grid_dim)
{
    return coord.x < grid_dim.x && coord.y < grid_dim.y && coord.z < grid_dim.z;
}

/**
 * @brief Converts 3D froxel coordinates (x, y, z) to a flat 1D buffer index.
 */
public uint froxel_coord_to_index(uint3 coord, uint3 grid_dim)
{
    return coord.x +
           coord.y * grid_dim.x +
           coord.z * grid_dim.x * grid_dim.y;
}

/**
 * @brief Converts a flat 1D froxel index back to 3D froxel coordinates (x, y, z).
 */
public uint3 index_to_froxel_coord(uint index, uint3 grid_dim)
{
    uint layer_size = max(1u, grid_dim.x * grid_dim.y);
    uint z          = index / layer_size;
    uint rem        = index - z * layer_size;
    uint y          = rem / max(1u, grid_dim.x);
    uint x          = rem - y * grid_dim.x;
    return uint3(x, y, z);
}

// =============================================================================
// 3. Depth Slice Mapping
// =============================================================================

/**
 * @brief Maps a continuous slice index in [0, grid_z] to positive view-space depth Z.
 */
public float froxel_slice_to_view_z(
    float slice,
    uint  grid_z,
    float near_plane,
    float far_plane,
    uint  distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float safe_n = max(near_plane, 0.001);
    float safe_f = max(far_plane, safe_n + 0.1);
    float t      = saturate(slice / float(max(grid_z, 1u)));

    if (distribution == FROXEL_DEPTH_LINEAR) {
        return lerp(safe_n, safe_f, t);
    }

    float log_ratio = log(safe_f / safe_n);
    return safe_n * exp(log_ratio * t);
}

/**
 * @brief Maps positive view-space depth Z to a continuous slice index in [0, grid_z].
 */
public float view_z_to_froxel_slice(
    float view_depth_z,
    uint  grid_z,
    float near_plane,
    float far_plane,
    uint  distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float safe_n   = max(near_plane, 0.001);
    float safe_f   = max(far_plane, safe_n + 0.1);
    float linear_z = clamp(abs(view_depth_z), safe_n, safe_f);

    if (distribution == FROXEL_DEPTH_LINEAR) {
        return ((linear_z - safe_n) / (safe_f - safe_n)) * float(grid_z);
    }

    float log_ratio = log(safe_f / safe_n);
    return (log(linear_z / safe_n) / log_ratio) * float(grid_z);
}

/**
 * @brief Returns (z_near, z_far) view-space depth bounds for a given froxel depth slice.
 */
public float2 froxel_slice_depth_bounds(
    uint  slice_z,
    uint  grid_z,
    float near_plane,
    float far_plane,
    uint  distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float z_near = froxel_slice_to_view_z(float(slice_z), grid_z, near_plane, far_plane, distribution);
    float z_far  = froxel_slice_to_view_z(float(slice_z + 1u), grid_z, near_plane, far_plane, distribution);
    return float2(z_near, z_far);
}

// =============================================================================
// 4. Screen / View / UVW Coordinate Conversions
// =============================================================================

/**
 * @brief Computes clamped 3D froxel coordinates from screen pixel position and view-space depth Z.
 */
public uint3 screen_pos_to_froxel_coord(
    float2 screen_pos,
    float  view_depth_z,
    uint3  grid_dim,
    float2 tile_size,
    float  near_plane,
    float  far_plane,
    uint   distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    uint tile_x = uint(max(0.0, screen_pos.x) / max(tile_size.x, 1.0));
    uint tile_y = uint(max(0.0, screen_pos.y) / max(tile_size.y, 1.0));

    float slice_f = view_z_to_froxel_slice(view_depth_z, grid_dim.z, near_plane, far_plane, distribution);
    uint  tile_z  = uint(clamp(slice_f, 0.0, float(max(grid_dim.z, 1u) - 1u)));

    return uint3(
        clamp(tile_x, 0u, max(grid_dim.x, 1u) - 1u),
        clamp(tile_y, 0u, max(grid_dim.y, 1u) - 1u),
        tile_z
    );
}

/**
 * @brief Computes clamped 1D froxel index from screen pixel position and view-space depth Z.
 */
public uint screen_pos_to_froxel_index(
    float2 screen_pos,
    float  view_depth_z,
    uint3  grid_dim,
    float2 tile_size,
    float  near_plane,
    float  far_plane,
    uint   distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    uint3 coord = screen_pos_to_froxel_coord(
        screen_pos,
        view_depth_z,
        grid_dim,
        tile_size,
        near_plane,
        far_plane,
        distribution
    );
    return froxel_coord_to_index(coord, grid_dim);
}

/**
 * @brief Converts 3D froxel coordinates to normalized [0, 1]^3 UVW coordinates for 3D texture sampling/writing.
 * @param jitter Sub-froxel offset in [0, 1]^3 (default 0.5 = froxel center).
 */
public float3 froxel_coord_to_uvw(uint3 coord, uint3 grid_dim, float3 jitter = float3(0.5, 0.5, 0.5))
{
    return (float3(coord) + jitter) / float3(max(grid_dim, uint3(1u, 1u, 1u)));
}

/**
 * @brief Converts a view-space position into normalized [0, 1]^3 froxel UVW coordinates.
 * Useful for sampling a 3D volumetric froxel texture at a shaded surface or ray point.
 */
public float3 view_pos_to_froxel_uvw(
    float3   view_pos,
    float4x4 proj_matrix,
    uint3    grid_dim,
    float    near_plane,
    float    far_plane,
    uint     distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float4 clip = mul(float4(view_pos, 1.0), proj_matrix);
    float2 ndc  = clip.xy / max(abs(clip.w), 1e-6);
    float2 uv   = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);

    float slice_f = view_z_to_froxel_slice(view_pos.z, grid_dim.z, near_plane, far_plane, distribution);
    float w       = slice_f / float(max(grid_dim.z, 1u));
    return float3(uv, saturate(w));
}

/**
 * @brief Reconstructs a view-space 3D position from normalized [0, 1]^3 froxel UVW coordinates.
 * Useful for volumetric injection and temporal reprojection.
 */
public float3 froxel_uvw_to_view_pos(
    float3   uvw,
    float4x4 inv_proj_matrix,
    uint3    grid_dim,
    float    near_plane,
    float    far_plane,
    uint     distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float2 ndc = float2(uvw.x * 2.0 - 1.0, 1.0 - uvw.y * 2.0);
    float4 c   = mul(float4(ndc, 0.5, 1.0), inv_proj_matrix);
    float3 ray = c.xyz / max(abs(c.w), 1e-6);
    ray *= 1.0 / max(abs(ray.z), 1e-6);

    float view_z = froxel_slice_to_view_z(uvw.z * float(grid_dim.z), grid_dim.z, near_plane, far_plane, distribution);
    return ray * view_z;
}

/**
 * @brief Reconstructs a view-space 3D position for a froxel coordinate with optional sub-froxel jitter.
 */
public float3 froxel_coord_to_view_pos(
    uint3    coord,
    uint3    grid_dim,
    float4x4 inv_proj_matrix,
    float    near_plane,
    float    far_plane,
    float3   jitter = float3(0.5, 0.5, 0.5),
    uint     distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float3 uvw = froxel_coord_to_uvw(coord, grid_dim, jitter);
    return froxel_uvw_to_view_pos(uvw, inv_proj_matrix, grid_dim, near_plane, far_plane, distribution);
}

// =============================================================================
// 5. Froxel Frustum & Bounding Volume
// =============================================================================

/**
 * @brief Computes the view-space Axis-Aligned Bounding Box (AABB) enclosing a froxel frustum cell.
 */
public BoundingBox compute_froxel_view_aabb(
    uint3    coord,
    uint3    grid_dim,
    float2   tile_size,
    float2   screen_resolution,
    float4x4 inv_proj_matrix,
    float    near_plane,
    float    far_plane,
    uint     distribution = FROXEL_DEPTH_EXPONENTIAL)
{
    float2 depth_bounds = froxel_slice_depth_bounds(coord.z, grid_dim.z, near_plane, far_plane, distribution);
    float  z_near       = depth_bounds.x;
    float  z_far        = depth_bounds.y;

    float2 safe_res  = max(screen_resolution, float2(1.0, 1.0));
    float2 min_pixel = float2(coord.xy) * tile_size;
    float2 max_pixel = min(min_pixel + tile_size, safe_res);

    float2 ndc_min = float2(
        (min_pixel.x / safe_res.x) * 2.0 - 1.0,
        1.0 - (max_pixel.y / safe_res.y) * 2.0
    );
    float2 ndc_max = float2(
        (max_pixel.x / safe_res.x) * 2.0 - 1.0,
        1.0 - (min_pixel.y / safe_res.y) * 2.0
    );

    float4 c0 = mul(float4(ndc_min.x, ndc_min.y, 0.5, 1.0), inv_proj_matrix);
    float4 c1 = mul(float4(ndc_max.x, ndc_min.y, 0.5, 1.0), inv_proj_matrix);
    float4 c2 = mul(float4(ndc_min.x, ndc_max.y, 0.5, 1.0), inv_proj_matrix);
    float4 c3 = mul(float4(ndc_max.x, ndc_max.y, 0.5, 1.0), inv_proj_matrix);

    float3 ray0 = c0.xyz / c0.w;
    float3 ray1 = c1.xyz / c1.w;
    float3 ray2 = c2.xyz / c2.w;
    float3 ray3 = c3.xyz / c3.w;

    ray0 *= 1.0 / max(abs(ray0.z), 1e-6);
    ray1 *= 1.0 / max(abs(ray1.z), 1e-6);
    ray2 *= 1.0 / max(abs(ray2.z), 1e-6);
    ray3 *= 1.0 / max(abs(ray3.z), 1e-6);

    float3 p_near0 = ray0 * z_near;
    float3 p_near1 = ray1 * z_near;
    float3 p_near2 = ray2 * z_near;
    float3 p_near3 = ray3 * z_near;

    float3 p_far0 = ray0 * z_far;
    float3 p_far1 = ray1 * z_far;
    float3 p_far2 = ray2 * z_far;
    float3 p_far3 = ray3 * z_far;

    BoundingBox box;
    box.min = min(min(min(p_near0, p_near1), min(p_near2, p_near3)),
                  min(min(p_far0, p_far1), min(p_far2, p_far3)));
    box.max = max(max(max(p_near0, p_near1), max(p_near2, p_near3)),
                  max(max(p_far0, p_far1), max(p_far2, p_far3)));
    return box;
}

/**
 * @brief Overload of `compute_froxel_view_aabb` taking a `FroxelGridParams` struct.
 */
public BoundingBox compute_froxel_view_aabb(
    uint3            coord,
    FroxelGridParams params,
    float4x4         inv_proj_matrix)
{
    return compute_froxel_view_aabb(
        coord,
        params.grid_dim,
        params.tile_size,
        params.screen_resolution,
        inv_proj_matrix,
        params.near_plane,
        params.far_plane,
        params.depth_distribution
    );
}
