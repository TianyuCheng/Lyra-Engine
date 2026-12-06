module GPUDrivenCommon;

import lyra;

/**
 * @brief Per-instance bounding volume, material, and random-access geometry metadata (144 bytes).
 */
public struct InstanceData
{
    public float4x4 model;
    public float4x4 prev_model;
    public float4   aabb_min_pad;    // xyz: aabb_min
    public float4   aabb_max_radius; // xyz: aabb_max, w: bounding_radius
    public uint     draw_command_index;
    public uint     instance_index;
    public uint     material_id;
    public uint     shading_model_bucket;
    public uint     vertex_buffer_idx;
    public uint     index_buffer_idx;
    public uint     vertex_byte_offset;
    public uint     index_byte_offset;
    public uint     first_index;
    public uint     index_stride;
    public uint     normal_byte_offset;
    public uint     uv_byte_offset;
    public uint     albedo_tex_idx;
    public uint     normal_tex_idx;
    public uint     mr_tex_idx;
    public uint     emissive_tex_idx;
};

/**
 * @brief Camera, lighting, and pass uniform payload for VisibilityBuffer & VisibilityShading (272 bytes).
 */
public struct VisCameraData
{
    public float4x4 view_proj;
    public float4x4 inv_view_proj;
    public float4x4 light_view_proj;
    public float4   camera_pos_fov;
    public float4   light_dir_intensity;
    public float4   light_color_ambient;
    public float4   ambient_color_pad;
    public float4   screen_size_params; // xy = extent, z = target_shading_bucket, w = active_instance_id
};
