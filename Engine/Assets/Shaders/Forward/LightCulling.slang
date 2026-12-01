import lyra;
import Common.Lighting;
import Common.Froxel;
import Common.Culling;

struct LightCullingParams
{
    float4x4 view_matrix;
    float4x4 proj_matrix;
    float4x4 inv_proj_matrix;
    float2   screen_resolution;
    float    near_plane;
    float    far_plane;
    uint     cluster_grid_x;
    uint     cluster_grid_y;
    uint     cluster_grid_z;
    uint     num_lights;

    property uint3 cluster_grid_dim { get { return uint3(cluster_grid_x, cluster_grid_y, cluster_grid_z); } }
};

[[lyra::immediates]]
ConstantBuffer<LightCullingParams> params;

[[lyra::binding(0, 0)]]
StructuredBuffer<LightData> lights;

[[lyra::binding(1, 0)]]
RWStructuredBuffer<ClusterRecord> cluster_grid;

[[lyra::binding(2, 0)]]
RWStructuredBuffer<uint> light_index_list;

static const uint MAX_LIGHTS_PER_CLUSTER = 64;

[shader("compute")]
[numthreads(32, 32, 1)]
void csmain(uint3 dispatch_thread_id : SV_DispatchThreadID)
{
    uint3 cluster_coord = dispatch_thread_id;
    if (!is_valid_froxel_coord(cluster_coord, params.cluster_grid_dim)) {
        return;
    }

    uint cluster_index = froxel_coord_to_index(cluster_coord, params.cluster_grid_dim);
    uint base_offset   = cluster_index * MAX_LIGHTS_PER_CLUSTER;
    uint visible_count = 0;

    // 1. Compute view-space AABB for this froxel cell (16x16 tiles, exponential depth slices)
    BoundingBox aabb = compute_froxel_view_aabb(
        cluster_coord,
        params.cluster_grid_dim,
        float2(16.0, 16.0),
        params.screen_resolution,
        params.inv_proj_matrix,
        params.near_plane,
        params.far_plane,
        FROXEL_DEPTH_EXPONENTIAL
    );

    // 2. Test lights against the froxel bounding AABB
    for (uint i = 0; i < params.num_lights && visible_count < MAX_LIGHTS_PER_CLUSTER; ++i) {
        LightData light = lights[i];
        if (light.type == 0) {
            // Directional light affects all clusters
            light_index_list[base_offset + visible_count] = i;
            visible_count++;
            continue;
        }

        // Transform light position into view space
        float4 view_pos     = mul(float4(light.position, 1.0), params.view_matrix);
        float3 light_center = view_pos.xyz;

        // Closest point on AABB to light sphere center
        float3 closest = clamp(light_center, aabb.min, aabb.max);
        float3 delta   = light_center - closest;
        float  dist_sq = dot(delta, delta);

        if (dist_sq <= (light.range * light.range)) {
            light_index_list[base_offset + visible_count] = i;
            visible_count++;
        }
    }

    ClusterRecord record;
    record.offset = base_offset;
    record.count  = visible_count;
    cluster_grid[cluster_index] = record;
}
