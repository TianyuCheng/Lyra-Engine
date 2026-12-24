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

/**
 * @brief Camera, screen, and culling configuration uniforms (224 bytes).
 */
public struct CameraData
{
    public float4x4 view_proj;
    public float4   frustum_planes[6];
    public float4   camera_pos_fov; // xyz: camera_pos, w: fov_y
    public float2   screen_size;
    public float    min_pixel_size;
    public uint     enable_frustum_culling;
    public uint     enable_hiz_culling;
    public uint     enable_cone_culling;
    public uint     enable_two_phase_culling;
    public uint     culling_phase; // CullingPhase: 0 for EARLY (Phase 1), 1 for LATE (Phase 2)
    public uint     reverse_z;     // 1 if using reverse floating-point depth, 0 for standard
    public uint     num_meshlets;
    public uint     num_instances;
};

/**
 * @brief Matches MeshletDesc in Engine/Include/Lyra/Assets/Format/MeshAsset.h (32 bytes).
 */
public struct GPUMeshletDesc
{
    public float3 center;
    public float  radius;
    public uint   cone_data;             // cone_axis[3] signed s8 in lower 24 bits, cone_cutoff in high 8 bits
    public uint   vertex_offset;
    public uint   triangle_offset;
    public uint   vertex_triangle_count; // low 16: vertex_count, high 16: triangle_count
};

/**
 * @brief Matches GPUDrawMeshTasksIndirectCommand across RHI backends (12 bytes).
 */
public struct GPUDrawMeshTasksIndirectCommand
{
    public uint group_count_x;
    public uint group_count_y;
    public uint group_count_z;
};
