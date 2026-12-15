#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_TYPES_H
#define LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_TYPES_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/MaterialParams.h>

namespace lyra
{

    /**
     * @brief Two-Phase GPU culling execution phase matching sys://Shaders/GPUDriven/Culling.slang.
     */
    enum struct CullingPhase : uint
    {
        EARLY = 0, ///< Phase 1: Test against previous frame Hi-Z depth history
        LATE  = 1, ///< Phase 2: Re-test occluded objects against current frame Hi-Z pyramid
    };

    /**
     * @brief Dynamic visibility state preserved in visibility_history across culling phases.
     */
    enum struct VisibilityState : uint
    {
        OCCLUDED = 0, ///< Occluded in Phase 1; candidate for Phase 2 re-testing
        VISIBLE  = 1, ///< Visible in current phase; emitted for indirect drawing
        CULLED   = 2, ///< Culled (frustum, subpixel, normal cone, or persistently occluded)
    };

    /**
     * @brief GPU camera and culling configuration uniforms matching CameraData in
     *        sys://Shaders/GPUDriven/Culling.slang.
     */
    struct alignas(16) GPUCameraData
    {
        Matrix4x4 view_proj;
        Vector4   frustum_planes[6];
        Vector4   camera_pos_fov; ///< xyz: camera_pos, w: fov_y
        Vector2   screen_size;
        float     min_pixel_size;
        uint      enable_frustum_culling;
        uint      enable_hiz_culling;
        uint      enable_cone_culling;
        uint      enable_two_phase_culling;
        uint      culling_phase; ///< CullingPhase (0 = EARLY / Phase 1, 1 = LATE / Phase 2)
        uint      reverse_z;
        uint      num_meshlets;
        uint      num_instances;
    };
    static_assert(sizeof(GPUCameraData) == 224, "GPUCameraData must be 224 bytes matching Culling.slang");

    /**
     * @brief Per-instance data matching InstanceData in sys://Shaders/GPUDriven/Culling.slang (144 bytes).
     */
    struct alignas(16) GPUDrivenInstanceData
    {
        Matrix4x4 model;
        Matrix4x4 prev_model;
        Vector4   aabb_min_pad{0.0f};                      ///< xyz: aabb_min
        Vector4   aabb_max_radius{0.0f, 0.0f, 0.0f, 1.0f}; ///< xyz: aabb_max, w: bounding_radius
        uint      draw_command_index   = 0;
        uint      instance_index       = 0;
        uint      material_id          = 0;
        uint      shading_model_bucket = 0;
        uint      vertex_buffer_idx    = 0;
        uint      index_buffer_idx     = 0;
        uint      vertex_byte_offset   = 0;
        uint      index_byte_offset    = 0;
        uint      first_index          = 0;
        uint      index_stride         = 4;
        uint      normal_byte_offset   = ~0u;
        uint      uv_byte_offset       = ~0u;
        uint      albedo_tex_idx       = ~0u;
        uint      normal_tex_idx       = ~0u;
        uint      mr_tex_idx           = ~0u;
        uint      emissive_tex_idx     = ~0u;
    };
    static_assert(sizeof(GPUDrivenInstanceData) == 224, "GPUDrivenInstanceData must be 224 bytes matching GPUDrivenCommon.slang");

    /**
     * @brief Camera, lighting, and shading pass uniforms for VisibilityBuffer & VisibilityShading (272 bytes).
     */
    struct alignas(16) GPUVisCameraData
    {
        Matrix4x4 view_proj;
        Matrix4x4 inv_view_proj;
        Matrix4x4 light_view_proj;
        Vector4   camera_pos_fov;      ///< xyz = camera_pos, w = fov_y
        Vector4   light_dir_intensity; ///< xyz = normalized L, w = sun_intensity
        Vector4   light_color_ambient; ///< rgb = sun_color, w = ambient_intensity
        Vector4   ambient_color_pad;   ///< rgb = ambient_color, w = has_shadows
        Vector4   screen_size_params;  ///< xy = extent, z = target_shading_bucket, w = active_instance_id
    };
    static_assert(sizeof(GPUVisCameraData) == 272, "GPUVisCameraData must be 272 bytes matching GPUDrivenCommon.slang");

    struct alignas(16) GPUMaterialClassifyParams
    {
        uint width                = 0;
        uint height               = 0;
        uint tiles_x              = 0;
        uint tiles_y              = 0;
        uint num_buckets          = 0;
        uint max_tiles_per_bucket = 0;
        uint pad0                 = 0;
        uint pad1                 = 0;
    };
    static_assert(sizeof(GPUMaterialClassifyParams) == 32, "GPUMaterialClassifyParams must be 32 bytes matching MaterialClassify.slang");

    struct alignas(16) GPUTileShadeParams
    {
        uint bucket_offset = 0;
        uint width         = 0;
        uint height        = 0;
        uint pad0          = 0;
    };
    static_assert(sizeof(GPUTileShadeParams) == 16, "GPUTileShadeParams must be 16 bytes matching VisibilityShadingCompute.slang");

    struct alignas(16) GPUMotionVectorParams
    {
        Matrix4x4 unjittered_view_proj;
        Matrix4x4 unjittered_inv_view_proj;
        Matrix4x4 prev_view_proj;
        Matrix4x4 view_proj;
        uint      width  = 0;
        uint      height = 0;
        uint      pad0   = 0;
        uint      pad1   = 0;
    };
    static_assert(sizeof(GPUMotionVectorParams) == 272, "GPUMotionVectorParams must be 272 bytes matching MotionVectors.slang");

    /**
     * @brief GPU camera, material, and lighting parameters matching MeshletCamera in sys://Shaders/GPUDriven/Meshlet.slang.
     */
    struct alignas(16) GPUMeshletCameraData
    {
        Matrix4x4      view_proj;
        Matrix4x4      model;
        Vector4        frustum_planes[6];
        Vector4        camera_pos_fov; ///< xyz = camera_pos, w = fov_y
        Vector2        screen_size;
        float          min_pixel_size;
        uint           enable_cone_culling;
        uint           num_meshlets;
        uint           padding[3];
        MaterialParams material;            ///< 80-byte unified material parameters
        Vector4        light_dir_intensity; ///< xyz = normalized L (towards light), w = intensity
        Vector4        light_color_ambient; ///< rgb = light color, w = ambient_intensity
        Vector4        ambient_color_pad;   ///< rgb = ambient_color, w = unused
    };
    static_assert(sizeof(GPUMeshletCameraData) == 400, "GPUMeshletCameraData must be 400 bytes matching Meshlet.slang");

    /**
     * @brief Per-frame telemetry counters exposed in the renderer inspector.
     */
    struct GPUDrivenTelemetry
    {
        uint meshlets_rendered = 0;
        uint phase1_culled     = 0;
        uint phase2_revealed   = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_TYPES_H
