import lyra;
import Common.Constants;
import Common.Lighting;
import Common.Froxel;
import Common.Culling;

static const uint LIGHT_CULLING_MODE_FIXED   = 0u;
static const uint LIGHT_CULLING_MODE_COMPACT = 1u;
static const uint WORKGROUP_THREADS          = 64u; // 8 x 8 x 1

struct LightCullingParams
{
    float4x4         view_matrix;
    float4x4         inv_proj_matrix;
    FroxelGridParams froxel;
    uint             num_lights;
    uint             max_lights_per_cluster;
    uint             max_index_count;
    uint             allocation_mode;
};

struct LightCullingStats
{
    uint allocated_indices;
    uint total_light_refs;
    uint written_light_refs;
    uint overflow_clusters;
    uint dropped_light_refs;
    uint max_lights_per_cluster;
    uint non_empty_clusters;
    uint capacity_indices;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<LightCullingParams> params;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<LightCullingStats> stats_buffer;

[[lyra::binding(2, 0)]]
StructuredBuffer<LightData> lights;

[[lyra::binding(3, 0)]]
RWStructuredBuffer<ClusterRecord> cluster_grid;

[[lyra::binding(4, 0)]]
RWStructuredBuffer<uint> light_index_list;

groupshared uint s_visible_counts[WORKGROUP_THREADS];
groupshared uint s_written_counts[WORKGROUP_THREADS];
groupshared uint s_dropped_counts[WORKGROUP_THREADS];
groupshared uint s_local_offsets[WORKGROUP_THREADS];
groupshared uint s_group_base_offset;

bool test_local_light_against_aabb(LightData light, BoundingBox aabb, float3 aabb_center, float aabb_radius)
{
    // Directional lights (type == 0) are evaluated explicitly in shading passes, never via cluster lists
    if (light.type == 0u || light.range <= 0.0) {
        return false;
    }

    // Transform light position into view space
    float3 light_center = mul(float4(light.position, 1.0), params.view_matrix).xyz;

    // 1. Sphere vs AABB test (point and spot lights)
    float3 closest = clamp(light_center, aabb.min, aabb.max);
    float3 delta   = light_center - closest;
    float  dist_sq = dot(delta, delta);
    if (dist_sq > (light.range * light.range)) {
        return false;
    }

    // 2. Conservative cone vs bounding-sphere test for narrow spot lights (type == 2)
    if (light.type == 2u && light.spot_outer_angle > 0.0 && light.spot_outer_angle < HALF_PI) {
        float dir_len_sq = dot(light.direction, light.direction);
        if (dir_len_sq > 1e-8) {
            float3 spot_dir_view = normalize(mul(float4(light.direction, 0.0), params.view_matrix).xyz);
            float3 v             = aabb_center - light_center;
            float  v_len_sq      = dot(v, v);
            float  v1_len        = dot(v, spot_dir_view);

            // Completely behind apex plane or past cone range
            if (v1_len < -aabb_radius || v1_len > (light.range + aabb_radius)) {
                return false;
            }

            float sin_a = sin(light.spot_outer_angle);
            float cos_a = cos(light.spot_outer_angle);
            float perp  = sqrt(max(v_len_sq - v1_len * v1_len, 0.0));
            float dist  = cos_a * perp - v1_len * sin_a;
            if (dist > aabb_radius) {
                return false;
            }
        }
    }

    return true;
}

void finalize_cluster_and_stats(
    bool valid,
    uint cluster_index,
    uint group_index,
    uint visible_count,
    uint written_count,
    uint dropped_count)
{
    __target_switch
    {
    case cpp:
        // SoftGPU host-CPU target: no workgroup sync or Interlocked atomics; write per-cluster
        // intermediate counts disjointly so parallel_for is race-free, then cs_cpu_finalize resolves offsets & stats.
        if (valid) {
            ClusterRecord record;
            if (params.allocation_mode == LIGHT_CULLING_MODE_FIXED) {
                record.offset = visible_count; // stash true visible count for cs_cpu_finalize
                record.count  = written_count;
            } else {
                record.offset = visible_count;
                record.count  = visible_count;
            }
            cluster_grid[cluster_index] = record;
        }
        break;

    default:
        // GPU path: compact reservation and stats reduction in groupshared memory (1 atomic batch per workgroup)
        s_visible_counts[group_index] = visible_count;
        GroupMemoryBarrierWithGroupSync();

        if (params.allocation_mode == LIGHT_CULLING_MODE_COMPACT) {
            if (group_index == 0u) {
                uint running_offset = 0u;
                for (uint lane = 0u; lane < WORKGROUP_THREADS; ++lane) {
                    s_local_offsets[lane] = running_offset;
                    running_offset += s_visible_counts[lane];
                }

                uint base = 0u;
                if (running_offset > 0u) {
                    InterlockedAdd(stats_buffer[0].allocated_indices, running_offset, base);
                }
                s_group_base_offset = base;
            }
            GroupMemoryBarrierWithGroupSync();

            if (valid) {
                uint base_offset = s_group_base_offset + s_local_offsets[group_index];
                if (visible_count > 0u && base_offset < params.max_index_count) {
                    written_count = min(visible_count, params.max_index_count - base_offset);
                } else {
                    written_count = 0u;
                }
                dropped_count = visible_count - written_count;

                ClusterRecord record;
                record.offset               = written_count > 0u ? base_offset : 0u;
                record.count                = written_count;
                cluster_grid[cluster_index] = record;
            }
        }

        s_written_counts[group_index] = written_count;
        s_dropped_counts[group_index] = dropped_count;
        GroupMemoryBarrierWithGroupSync();

        if (group_index == 0u) {
            uint group_refs      = 0u;
            uint group_written   = 0u;
            uint group_dropped   = 0u;
            uint group_overflows = 0u;
            uint group_non_empty = 0u;
            uint group_max       = 0u;

            for (uint lane = 0u; lane < WORKGROUP_THREADS; ++lane) {
                uint vis = s_visible_counts[lane];
                uint wr  = s_written_counts[lane];
                uint dr  = s_dropped_counts[lane];
                group_refs += vis;
                group_written += wr;
                group_dropped += dr;
                if (dr > 0u) {
                    group_overflows++;
                }
                if (vis > 0u) {
                    group_non_empty++;
                }
                group_max = max(group_max, vis);
            }

            if (group_refs > 0u) {
                InterlockedAdd(stats_buffer[0].total_light_refs, group_refs);
            }
            if (group_written > 0u) {
                InterlockedAdd(stats_buffer[0].written_light_refs, group_written);
            }
            if (group_dropped > 0u) {
                InterlockedAdd(stats_buffer[0].dropped_light_refs, group_dropped);
            }
            if (group_overflows > 0u) {
                InterlockedAdd(stats_buffer[0].overflow_clusters, group_overflows);
            }
            if (group_non_empty > 0u) {
                InterlockedAdd(stats_buffer[0].non_empty_clusters, group_non_empty);
            }
            if (group_max > 0u) {
                InterlockedMax(stats_buffer[0].max_lights_per_cluster, group_max);
            }
        }
        break;
    }
}

/**
 * @brief Pass 1 (COMPACT) or single-pass (FIXED) light culling with occupancy/overflow telemetry.
 */
[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 dispatch_thread_id : SV_DispatchThreadID, uint group_index : SV_GroupIndex)
{
    uint3 cluster_coord = dispatch_thread_id;
    bool  valid         = is_valid_froxel_coord(cluster_coord, params.froxel.grid_dim);

    uint cluster_index = 0u;
    uint visible_count = 0u;
    uint written_count = 0u;
    uint dropped_count = 0u;

    if (valid) {
        cluster_index = froxel_coord_to_index(cluster_coord, params.froxel.grid_dim);

        BoundingBox aabb        = compute_froxel_view_aabb(cluster_coord, params.froxel, params.inv_proj_matrix);
        float3      aabb_center = 0.5 * (aabb.min + aabb.max);
        float       aabb_radius = length(aabb.max - aabb_center);

        if (params.allocation_mode == LIGHT_CULLING_MODE_FIXED) {
            uint per_cluster_cap = params.max_lights_per_cluster;
            uint base_offset     = cluster_index * per_cluster_cap;

            // Scan all lights so overflow and max occupancy counters are exact
            for (uint i = 0u; i < params.num_lights; ++i) {
                if (test_local_light_against_aabb(lights[i], aabb, aabb_center, aabb_radius)) {
                    if (written_count < per_cluster_cap && (base_offset + written_count) < params.max_index_count) {
                        light_index_list[base_offset + written_count] = i;
                        written_count++;
                    }
                    visible_count++;
                }
            }

            dropped_count = visible_count - written_count;

            ClusterRecord record;
            record.offset               = written_count > 0u ? base_offset : 0u;
            record.count                = written_count;
            cluster_grid[cluster_index] = record;
        } else {
            // COMPACT pass 1: count all intersecting local lights (no per-cluster cap)
            for (uint i = 0u; i < params.num_lights; ++i) {
                if (test_local_light_against_aabb(lights[i], aabb, aabb_center, aabb_radius)) {
                    visible_count++;
                }
            }
        }
    }

    finalize_cluster_and_stats(valid, cluster_index, group_index, visible_count, written_count, dropped_count);
}

/**
 * @brief Resets telemetry counters and records the active index-list capacity.
 * Uses [numthreads(8, 8, 1)] to match csmain/cs_write for single-module Metal threadgroup metadata.
 */
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_clear_stats(uint group_index : SV_GroupIndex)
{
    if (group_index != 0u) {
        return;
    }

    LightCullingStats zero_stats;
    zero_stats.allocated_indices      = 0u;
    zero_stats.total_light_refs       = 0u;
    zero_stats.written_light_refs     = 0u;
    zero_stats.overflow_clusters      = 0u;
    zero_stats.dropped_light_refs     = 0u;
    zero_stats.max_lights_per_cluster = 0u;
    zero_stats.non_empty_clusters     = 0u;
    zero_stats.capacity_indices       = params.max_index_count;
    stats_buffer[0]                   = zero_stats;
}

/**
 * @brief SoftGPU-only sequential prefix-sum & stats aggregator (dispatched (1,1,1) after csmain).
 */
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_cpu_finalize(uint group_index : SV_GroupIndex)
{
    if (group_index != 0u) {
        return;
    }

    uint total_clusters  = params.froxel.total_froxels;
    uint cursor          = 0u;
    uint total_refs      = 0u;
    uint written_refs    = 0u;
    uint overflow_cnt    = 0u;
    uint dropped_refs    = 0u;
    uint max_lights      = 0u;
    uint non_empty_cnt   = 0u;
    uint per_cluster_cap = params.max_lights_per_cluster;

    for (uint c = 0u; c < total_clusters; ++c) {
        ClusterRecord rec = cluster_grid[c];
        uint          vis = rec.offset;
        uint          wr  = 0u;
        uint          off = 0u;

        if (params.allocation_mode == LIGHT_CULLING_MODE_FIXED) {
            wr  = rec.count;
            off = wr > 0u ? (c * per_cluster_cap) : 0u;
        } else {
            uint base = cursor;
            cursor += vis;
            if (vis > 0u && base < params.max_index_count) {
                wr  = min(vis, params.max_index_count - base);
                off = wr > 0u ? base : 0u;
            }
        }

        uint dr = vis - wr;
        ClusterRecord final_rec;
        final_rec.offset = off;
        final_rec.count  = wr;
        cluster_grid[c]  = final_rec;

        total_refs += vis;
        written_refs += wr;
        dropped_refs += dr;
        if (dr > 0u) {
            overflow_cnt++;
        }
        if (vis > 0u) {
            non_empty_cnt++;
        }
        max_lights = max(max_lights, vis);
    }

    LightCullingStats out_stats;
    out_stats.allocated_indices      = cursor;
    out_stats.total_light_refs       = total_refs;
    out_stats.written_light_refs     = written_refs;
    out_stats.overflow_clusters      = overflow_cnt;
    out_stats.dropped_light_refs     = dropped_refs;
    out_stats.max_lights_per_cluster = max_lights;
    out_stats.non_empty_clusters     = non_empty_cnt;
    out_stats.capacity_indices       = params.max_index_count;
    stats_buffer[0]                  = out_stats;
}

/**
 * @brief Pass 2 (COMPACT): writes intersecting local light indices into each cluster's reserved compact span.
 */
[shader("compute")]
[numthreads(8, 8, 1)]
void cs_write(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint3 cluster_coord = dispatch_thread_id;
    if (!is_valid_froxel_coord(cluster_coord, params.froxel.grid_dim)) {
        return;
    }

    if (stats_buffer[0].written_light_refs == 0u) {
        return;
    }

    uint          cluster_index = froxel_coord_to_index(cluster_coord, params.froxel.grid_dim);
    ClusterRecord record        = cluster_grid[cluster_index];
    if (record.count == 0u) {
        return;
    }

    BoundingBox aabb        = compute_froxel_view_aabb(cluster_coord, params.froxel, params.inv_proj_matrix);
    float3      aabb_center = 0.5 * (aabb.min + aabb.max);
    float       aabb_radius = length(aabb.max - aabb_center);

    uint written = 0u;
    for (uint i = 0u; i < params.num_lights && written < record.count; ++i) {
        if (test_local_light_against_aabb(lights[i], aabb, aabb_center, aabb_radius)) {
            uint dst = record.offset + written;
            if (dst < params.max_index_count) {
                light_index_list[dst] = i;
            }
            written++;
        }
    }
}
