import lyra;
import Common.Culling;

/**
 * @brief Camera, screen, and culling configuration uniforms (224 bytes).
 */
public struct CameraData
{
    float4x4 view_proj;
    float4   frustum_planes[6];
    float3   camera_pos;
    float    fov_y;
    float2   screen_size;
    float    min_pixel_size;
    uint     enable_frustum_culling;
    uint     enable_hiz_culling;
    uint     enable_cone_culling;
    uint     enable_two_phase_culling;
    uint     culling_phase; // CullingPhase: 0 for EARLY (Phase 1), 1 for LATE (Phase 2)
    uint     reverse_z;     // 1 if using reverse floating-point depth, 0 for standard
    uint     num_meshlets;
    uint     padding;
};

/**
 * @brief Per-instance bounding volume and draw metadata (112 bytes).
 */
public struct InstanceData
{
    float4x4 model;
    float3   aabb_min;
    float    padding0;
    float3   aabb_max;
    float    bounding_radius;
    uint     draw_command_index;
    uint     instance_index;
    uint2    padding1;
};

/**
 * @brief Matches indirect indexed draw arguments layout across all RHI backends.
 */
public struct GPUDrawIndexedIndirectCommand
{
    uint index_count;
    uint instance_count;
    uint first_index;
    int  base_vertex;
    uint first_instance;
};

/**
 * @brief Matches MeshletDesc in Engine/Include/Lyra/Assets/Format/MeshAsset.h (32 bytes).
 */
public struct GPUMeshletDesc
{
    float3 center;
    float  radius;
    uint   cone_data;             // cone_axis[3] signed s8 in lower 24 bits, cone_cutoff in high 8 bits
    uint   vertex_offset;
    uint   triangle_offset;
    uint   vertex_triangle_count; // low 16: vertex_count, high 16: triangle_count
};

/**
 * @brief Matches GPUDrawMeshTasksIndirectCommand across RHI backends (12 bytes).
 */
public struct GPUDrawMeshTasksIndirectCommand
{
    uint group_count_x;
    uint group_count_y;
    uint group_count_z;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<CameraData> camera;

[[lyra::binding(1, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<GPUDrawIndexedIndirectCommand> draw_commands;

[[lyra::binding(3, 0)]]
Texture2D<float> hiz_pyramid;

[[lyra::binding(4, 0)]]
SamplerState point_sampler;

[[lyra::binding(5, 0)]]
StructuredBuffer<GPUMeshletDesc> meshlets;

[[lyra::binding(6, 0)]]
RWStructuredBuffer<GPUDrawMeshTasksIndirectCommand> mesh_draw_commands;

[[lyra::binding(7, 0)]]
RWStructuredBuffer<uint> visibility_history;

[[lyra::binding(8, 0)]]
RWStructuredBuffer<uint> visible_meshlet_indices;

/**
 * @brief Encapsulates camera view parameters, Hi-Z depth pyramid sampling,
 *        and geometric culling predicates.
 */
public struct CullingContext
{
    public CameraData       camera;
    public Texture2D<float> hiz_pyramid;
    public SamplerState     point_sampler;

    /**
     * @brief Sphere vs Frustum planes culling test.
     */
    public bool test_sphere_frustum(float3 center, float radius)
    {
        if (camera.enable_frustum_culling == 0) {
            return false;
        }
        return cull_sphere_frustum(camera.frustum_planes, center, radius);
    }

    /**
     * @brief Screen-space projected subpixel size culling test.
     */
    public bool test_subpixel(float3 center, float radius)
    {
        return cull_subpixel_size(center, radius, camera.camera_pos, camera.fov_y, camera.screen_size.y, camera.min_pixel_size);
    }

    /**
     * @brief Meshlet / cluster normal cone backface culling test.
     */
    public bool test_cone(float3 apex, float3 axis, float cutoff_sin)
    {
        if (camera.enable_cone_culling == 0 || length(axis) < 0.1) {
            return false;
        }
        return cull_cluster_cone(camera.camera_pos, apex, axis, cutoff_sin);
    }

    /**
     * @brief Screen-space projected bounding box Hi-Z occlusion test.
     */
    public bool test_hiz_occlusion(float3 aabb_min, float3 aabb_max)
    {
        if (camera.enable_hiz_culling == 0) {
            return false;
        }
        float4 screen_rect;
        float  min_depth, max_depth;
        if (project_aabb_to_screen_rect(aabb_min, aabb_max, camera.view_proj, screen_rect, min_depth, max_depth)) {
            float test_depth = (camera.reverse_z != 0) ? max_depth : min_depth;
            return cull_hiz_occlusion(hiz_pyramid, point_sampler, screen_rect, test_depth, camera.screen_size, camera.reverse_z != 0);
        }
        return false;
    }
};

/**
 * @brief Generic instance culling kernel specialized by phase policy.
 */
void execute_instance_culling<Phase : ICullingPhasePolicy>(uint instance_idx)
{
    uint total_instances, stride;
    instances.GetDimensions(total_instances, stride);

    if (instance_idx >= total_instances) {
        return;
    }

    if (camera.enable_two_phase_culling != 0) {
        uint prev_vis = visibility_history[instance_idx];
        if (!Phase.should_execute(prev_vis)) {
            return;
        }
    }

    InstanceData instance = instances[instance_idx];

    // 1. Transform bounding sphere to world space
    float3 center       = (instance.aabb_min + instance.aabb_max) * 0.5;
    float3 world_center = mul(instance.model, float4(center, 1.0)).xyz;
    float  world_radius = instance.bounding_radius * max(
        max(length(instance.model[0].xyz), length(instance.model[1].xyz)),
        length(instance.model[2].xyz));

    CullingContext ctx = { camera, hiz_pyramid, point_sampler };

    // 2. Frustum Culling
    if (ctx.test_sphere_frustum(world_center, world_radius)) {
        visibility_history[instance_idx] = (uint)Phase.on_pre_cull_failed();
        return;
    }

    // 3. Subpixel Culling
    if (ctx.test_subpixel(world_center, world_radius)) {
        visibility_history[instance_idx] = (uint)Phase.on_pre_cull_failed();
        return;
    }

    // 4. Hi-Z Occlusion Culling
    float3 world_min = world_center - float3(world_radius);
    float3 world_max = world_center + float3(world_radius);
    if (ctx.test_hiz_occlusion(world_min, world_max)) {
        visibility_history[instance_idx] = (uint)Phase.on_occlusion_failed(camera.enable_two_phase_culling != 0);
        return;
    }

    // 5. Passed all culling tests: emit to draw buffer and mark visible
    visibility_history[instance_idx] = (uint)Phase.on_passed();
    InterlockedAdd(draw_commands[instance.draw_command_index].instance_count, 1);
}

/**
 * @brief Generic meshlet cluster culling kernel specialized by phase policy.
 */
void execute_meshlet_culling<Phase : ICullingPhasePolicy>(uint meshlet_idx)
{
    if (meshlet_idx >= camera.num_meshlets) {
        return;
    }

    if (camera.enable_two_phase_culling != 0) {
        uint prev_vis = visibility_history[meshlet_idx];
        if (!Phase.should_execute(prev_vis)) {
            return;
        }
    }

    GPUMeshletDesc m = meshlets[meshlet_idx];

    // 1. Unpack normal cone data
    int cone_x = (int(m.cone_data << 24) >> 24);
    int cone_y = (int(m.cone_data << 16) >> 24);
    int cone_z = (int(m.cone_data << 8)  >> 24);
    int cutoff = (int(m.cone_data)        >> 24);

    float3 cone_axis   = float3(cone_x, cone_y, cone_z) / 127.0;
    float  cone_cutoff = float(cutoff) / 127.0;

    CullingContext ctx = { camera, hiz_pyramid, point_sampler };

    // 2. Normal cone backface culling
    if (ctx.test_cone(m.center, cone_axis, cone_cutoff)) {
        visibility_history[meshlet_idx] = (uint)Phase.on_pre_cull_failed();
        return;
    }

    // 3. Frustum culling of meshlet bounding sphere
    if (ctx.test_sphere_frustum(m.center, m.radius)) {
        visibility_history[meshlet_idx] = (uint)Phase.on_pre_cull_failed();
        return;
    }

    // 4. Hi-Z Occlusion Culling of meshlet
    float3 world_min = m.center - float3(m.radius);
    float3 world_max = m.center + float3(m.radius);
    if (ctx.test_hiz_occlusion(world_min, world_max)) {
        visibility_history[meshlet_idx] = (uint)Phase.on_occlusion_failed(camera.enable_two_phase_culling != 0);
        return;
    }

    // 5. Passed! Append meshlet to visible list and increment draw task count
    visibility_history[meshlet_idx] = (uint)Phase.on_passed();
    uint slot;
    InterlockedAdd(mesh_draw_commands[0].group_count_x, 1, slot);
    visible_meshlet_indices[slot] = meshlet_idx;
}

/**
 * @brief Unified instance culling entry point dynamically dispatching based on camera.culling_phase.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void csmain(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    if (camera.culling_phase == (uint)CullingPhase.LATE) {
        execute_instance_culling<LateCullingPhase>(dispatch_thread_id.x);
    } else {
        execute_instance_culling<EarlyCullingPhase>(dispatch_thread_id.x);
    }
}

/**
 * @brief Unified meshlet culling entry point dynamically dispatching based on camera.culling_phase.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_meshlet_cull(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    if (camera.culling_phase == (uint)CullingPhase.LATE) {
        execute_meshlet_culling<LateCullingPhase>(dispatch_thread_id.x);
    } else {
        execute_meshlet_culling<EarlyCullingPhase>(dispatch_thread_id.x);
    }
}

/**
 * @brief Specialized Phase 1 (Early) instance culling entry point.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_cull_instances_early(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    execute_instance_culling<EarlyCullingPhase>(dispatch_thread_id.x);
}

/**
 * @brief Specialized Phase 2 (Late) instance culling entry point.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_cull_instances_late(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    execute_instance_culling<LateCullingPhase>(dispatch_thread_id.x);
}

/**
 * @brief Specialized Phase 1 (Early) meshlet culling entry point.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_cull_meshlets_early(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    execute_meshlet_culling<EarlyCullingPhase>(dispatch_thread_id.x);
}

/**
 * @brief Specialized Phase 2 (Late) meshlet culling entry point.
 */
[shader("compute")]
[numthreads(64, 1, 1)]
void cs_cull_meshlets_late(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    execute_meshlet_culling<LateCullingPhase>(dispatch_thread_id.x);
}
