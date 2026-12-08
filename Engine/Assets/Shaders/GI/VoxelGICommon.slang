module VoxelGICommon;

public static const uint VOXEL_MAX_CASCADES   = 6u;
public static const uint VOXEL_ANISO_DIRS     = 6u;
public static const float VOXEL_FIXED_SCALE   = 1024.0;

/**
 * @brief Shared uniform parameters for Voxel GI clipmap passes.
 *        Matches `lyra::VoxelGIUniform` in `VoxelGIPass.cpp`.
 */
public struct VoxelGIParams
{
    public float4x4 inv_view_proj;
    public float4x4 view_proj;
    public float4   cascade_origin_size[VOXEL_MAX_CASCADES]; // xyz = world min corner, w = voxel_size
    public float4   sun_dir_intensity;                       // xyz = dir toward light, w = intensity
    public float4   sun_color_ambient;                       // rgb = sun color, w = ambient intensity
    public float4   ambient_color_pad;                       // rgb = ambient color, w = time
    public float4   camera_pos_trace;                        // xyz = camera pos, w = max_trace_distance
    public float2   screen_res;
    public uint     clipmap_res;
    public uint     cascade_count;
    public uint     proxy_count;
    public uint     diffuse_cones;
    public float    diffuse_intensity;
    public float    specular_intensity;
    public float    normal_offset;
    public uint     enable_specular;
    public uint     enable_multi_bounce;
    public uint     frame_index;
};

/**
 * @brief Compact world-space proxy AABB for off-screen / mesh voxel injection.
 *        Matches `lyra::GPUVoxelProxy` in `VoxelGIPass.cpp`.
 */
public struct GPUVoxelProxy
{
    public float4 aabb_min_pad; // xyz = world min, w = unused
    public float4 aabb_max_pad; // xyz = world max, w = unused
    public float4 albedo_pad;   // rgb = base color, w = metallic
    public float4 emissive_pad; // rgb = emissive color, w = unused
};

public bool world_to_voxel(
    float3 world_pos,
    float4 origin_size,
    uint   clipmap_res,
    out int3 voxel_coord)
{
    float3 rel  = (world_pos - origin_size.xyz) / max(origin_size.w, 1e-5);
    voxel_coord = int3(floor(rel));
    return all(voxel_coord >= int3(0)) && all(voxel_coord < int3(int(clipmap_res)));
}

public float3 voxel_to_world(uint3 voxel_coord, float4 origin_size)
{
    return origin_size.xyz + (float3(voxel_coord) + 0.5) * origin_size.w;
}

public uint voxel_linear_index(uint cascade, uint3 coord, uint res)
{
    return ((cascade * res + coord.z) * res + coord.y) * res + coord.x;
}
