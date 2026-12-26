import lyra;
import Common.Culling;
import GPUDriven.Culling;
import GPUDriven.GPUDrivenCommon;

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
