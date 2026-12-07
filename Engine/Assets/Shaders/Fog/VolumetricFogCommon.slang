module VolumetricFogCommon;

import Common.Constants;
import Common.Froxel;

/**
 * @brief Shared uniform parameters for all VolumetricFog passes.
 * Matches `lyra::VolumetricFogUniform` in `VolumetricFogPass.cpp`.
 */
public struct VolumetricFogParams
{
    public float4x4 inv_view_proj;
    public float4x4 prev_view_proj;
    public float4x4 view;
    public float4x4 cloud_light_view_proj;
    public float4   camera_pos_and_time;        // xyz = camera_pos, w = time
    public float4   screen_and_fog_planes;      // xy = screen_res, z = near_plane, w = max_fog_distance
    public uint4    froxel_dim_and_counts;      // xyz = grid_dim, w = volume_count
    public float4   global_fog_params;          // x = density, y = height_falloff, z = base_height, w = anisotropy
    public float4   global_fog_color_and_blend; // xyz = albedo, w = temporal_blend
    public float4   sun_dir_and_intensity;      // xyz = direction toward sun, w = intensity
    public float4   sun_color_and_ambient;      // xyz = sun_color, w = ambient_intensity
    public float4   ambient_color_and_jitter;   // xyz = ambient_color, w = frame_index
    public uint4    light_counts;               // x = dir_count, y = local_count, z = history_valid, w = unused

    public property float3 camera_pos       { get { return camera_pos_and_time.xyz; } }
    public property float  time             { get { return camera_pos_and_time.w; } }
    public property float2 screen_res       { get { return screen_and_fog_planes.xy; } }
    public property float  near_plane       { get { return screen_and_fog_planes.z; } }
    public property float  max_fog_distance { get { return screen_and_fog_planes.w; } }
    public property uint3  grid_dim         { get { return froxel_dim_and_counts.xyz; } }
    public property uint   volume_count     { get { return froxel_dim_and_counts.w; } }
    public property float  global_density   { get { return global_fog_params.x; } }
    public property float  height_falloff   { get { return global_fog_params.y; } }
    public property float  base_height      { get { return global_fog_params.z; } }
    public property float  global_g         { get { return global_fog_params.w; } }
    public property float3 global_albedo    { get { return global_fog_color_and_blend.xyz; } }
    public property float  temporal_blend   { get { return global_fog_color_and_blend.w; } }
    public property float3 sun_dir          { get { return sun_dir_and_intensity.xyz; } }
    public property float  sun_intensity    { get { return sun_dir_and_intensity.w; } }
    public property float3 sun_color        { get { return sun_color_and_ambient.xyz; } }
    public property float  ambient_intensity { get { return sun_color_and_ambient.w; } }
    public property float3 ambient_color    { get { return ambient_color_and_jitter.xyz; } }
    public property uint   frame_index      { get { return uint(ambient_color_and_jitter.w); } }
    public property uint   dir_light_count  { get { return light_counts.x; } }
    public property uint   local_light_count { get { return light_counts.y; } }
    public property bool   history_valid    { get { return light_counts.z != 0u; } }
    public property bool   has_cloud_shadow { get { return light_counts.w != 0u; } }
};

public float interleaved_gradient_noise(float2 pixel_coord, uint frame_index)
{
    float2 p = pixel_coord + float(frame_index & 63u) * 5.588238;
    return frac(52.9829189 * frac(dot(p, float2(0.06711056, 0.00583715))));
}

/**
 * @brief Reconstructs world-space position from a froxel coordinate and sub-slice offset in [0, 1].
 */
public float3 froxel_to_world_pos(uint3 coord, float slice_offset, VolumetricFogParams params)
{
    float2 uv  = (float2(coord.xy) + 0.5) / float2(max(params.grid_dim.xy, uint2(1u, 1u)));
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

    // unproject near and far points along the view ray
    float4 near_h = mul(float4(ndc, 0.0, 1.0), params.inv_view_proj);
    float4 far_h  = mul(float4(ndc, 1.0, 1.0), params.inv_view_proj);
    float3 near_w = near_h.xyz / max(abs(near_h.w), 1e-6);
    float3 far_w  = far_h.xyz / max(abs(far_h.w), 1e-6);

    float3 ray_dir = normalize(far_w - near_w);

    // view-space Z for this slice
    float slice_z = froxel_slice_to_view_z(
        float(coord.z) + slice_offset,
        params.grid_dim.z,
        params.near_plane,
        params.max_fog_distance,
        FROXEL_DEPTH_EXPONENTIAL);

    // convert view-space Z to ray distance along ray_dir
    float3 view_dir = mul(ray_dir, (float3x3)params.view);
    float  cos_z    = max(abs(view_dir.z), 1e-4);
    float  ray_t    = max(0.0, (slice_z - params.near_plane) / cos_z);
    return near_w + ray_dir * ray_t;
}

/**
 * @brief Computes slice thickness (in meters) along the view ray for slice z.
 */
public float froxel_slice_thickness(uint3 coord, VolumetricFogParams params)
{
    float2 uv  = (float2(coord.xy) + 0.5) / float2(max(params.grid_dim.xy, uint2(1u, 1u)));
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

    float4 near_h = mul(float4(ndc, 0.0, 1.0), params.inv_view_proj);
    float4 far_h  = mul(float4(ndc, 1.0, 1.0), params.inv_view_proj);
    float3 near_w = near_h.xyz / max(abs(near_h.w), 1e-6);
    float3 far_w  = far_h.xyz / max(abs(far_h.w), 1e-6);

    float3 ray_dir  = normalize(far_w - near_w);
    float3 view_dir = mul(ray_dir, (float3x3)params.view);
    float  cos_z    = max(abs(view_dir.z), 1e-4);

    float z0 = froxel_slice_to_view_z(float(coord.z), params.grid_dim.z, params.near_plane, params.max_fog_distance, FROXEL_DEPTH_EXPONENTIAL);
    float z1 = froxel_slice_to_view_z(float(coord.z + 1u), params.grid_dim.z, params.near_plane, params.max_fog_distance, FROXEL_DEPTH_EXPONENTIAL);
    return max(1e-4, (z1 - z0) / cos_z);
}

/**
 * @brief Maps a world-space position to normalized 3D froxel UVW coordinates for a given view-projection matrix.
 */
public float3 world_pos_to_froxel_uvw(float3 world_pos, float4x4 view_proj, float near_p, float far_p, uint grid_z)
{
    float4 clip = mul(float4(world_pos, 1.0), view_proj);
    if (clip.w <= 1e-5) {
        return float3(-1.0, -1.0, -1.0);
    }
    float3 ndc = clip.xyz / clip.w;
    float2 uv  = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);

    // view_z ~ clip.w for standard perspective projections
    float safe_n = max(near_p, 0.001);
    float safe_f = max(far_p, safe_n + 0.1);
    float w      = log(clamp(clip.w, safe_n, safe_f) / safe_n) / log(safe_f / safe_n);
    return float3(uv, w);
}
