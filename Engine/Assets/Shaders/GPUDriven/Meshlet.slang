import lyra;
import Common.Culling;

struct MeshletCamera
{
    float4x4 view_proj;
    float4   frustum_planes[6];
    float3   camera_pos;
    float    fov_y;
    float2   screen_size;
    float    min_pixel_size;
    uint     enable_cone_culling;
    uint     num_meshlets;
    uint3    padding;
};

struct GPUMeshlet
{
    float3 center;
    float  radius;
    uint   cone_data;
    uint   vertex_offset;
    uint   triangle_offset;
    uint   vertex_triangle_count;
};

struct MeshletVertex
{
    float3 position;
    float3 normal;
    float4 tangent;
    float2 uv;
};

struct MeshVertexOutput
{
    float4 position : SV_Position;
    float3 normal   : NORMAL;
    float4 color    : COLOR0;
    float2 uv       : TEXCOORD0;
};

struct TaskPayload
{
    uint meshlet_indices[32];
    uint meshlet_count;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<MeshletCamera> camera;

[[lyra::binding(1, 0)]]
StructuredBuffer<GPUMeshlet> meshlets;

[[lyra::binding(2, 0)]]
StructuredBuffer<uint> meshlet_vertices;

[[lyra::binding(3, 0)]]
StructuredBuffer<uint> meshlet_triangles;

[[lyra::binding(4, 0)]]
StructuredBuffer<MeshletVertex> vertex_buffer;

groupshared TaskPayload payload;

/**
 * @brief Task (Amplification) Shader for cluster-level dynamic cone and frustum culling.
 */
[shader("amplification")]
[numthreads(32, 1, 1)]
void asmain(
    uint3 dispatch_thread_id : SV_DispatchThreadID,
    uint  group_index        : SV_GroupIndex)
{
    if (group_index == 0) {
        payload.meshlet_count = 0;
    }
    GroupMemoryBarrierWithGroupSync();

    uint meshlet_id     = dispatch_thread_id.x;
    uint total_meshlets = camera.num_meshlets;

    bool visible = false;
    if (meshlet_id < total_meshlets) {
        GPUMeshlet m = meshlets[meshlet_id];

        // Normal cone culling
        int cone_x = (int(m.cone_data << 24) >> 24);
        int cone_y = (int(m.cone_data << 16) >> 24);
        int cone_z = (int(m.cone_data << 8)  >> 24);
        int cutoff = (int(m.cone_data)        >> 24);

        float3 cone_axis   = float3(cone_x, cone_y, cone_z) / 127.0;
        float  cone_cutoff = float(cutoff) / 127.0;

        visible = true;
        if (camera.enable_cone_culling != 0 && length(cone_axis) > 0.1) {
            if (cull_cluster_cone(camera.camera_pos, m.center, cone_axis, cone_cutoff)) {
                visible = false;
            }
        }

        if (visible) {
            if (cull_sphere_frustum(camera.frustum_planes, m.center, m.radius)) {
                visible = false;
            }
        }
    }

    if (visible) {
        uint slot;
        InterlockedAdd(payload.meshlet_count, 1, slot);
        if (slot < 32) {
            payload.meshlet_indices[slot] = meshlet_id;
        }
    }

    GroupMemoryBarrierWithGroupSync();
    DispatchMesh(payload.meshlet_count, 1, 1, payload);
}

/**
 * @brief Mesh Shader executing per cluster: unpacks vertices and micro-indices to primitives.
 */
[shader("mesh")]
[outputtopology("triangle")]
[numthreads(64, 1, 1)]
void msmain(
    in payload TaskPayload payload,
    in uint3 group_id : SV_GroupID,
    in uint thread_id : SV_GroupIndex,
    out vertices MeshVertexOutput out_vertices[64],
    out indices uint3 out_triangles[126])
{
    uint meshlet_id = payload.meshlet_indices[group_id.x];
    GPUMeshlet m    = meshlets[meshlet_id];

    uint vertex_count   = m.vertex_triangle_count & 0xFFFF;
    uint triangle_count = m.vertex_triangle_count >> 16;

    SetMeshOutputCounts(vertex_count, triangle_count);

    // Emit vertices
    for (uint v = thread_id; v < vertex_count; v += 64) {
        uint global_vert_idx = meshlet_vertices[m.vertex_offset + v];
        MeshletVertex vert   = vertex_buffer[global_vert_idx];

        MeshVertexOutput out_v;
        out_v.position = mul(camera.view_proj, float4(vert.position, 1.0));
        out_v.normal   = vert.normal;
        out_v.color    = float4(vert.normal * 0.5 + 0.5, 1.0);
        out_v.uv       = vert.uv;
        out_vertices[v] = out_v;
    }

    // Emit micro-indices (3 bytes per triangle packed in meshlet_triangles)
    for (uint t = thread_id; t < triangle_count; t += 64) {
        uint byte_offset = m.triangle_offset + t * 3;
        uint word0 = meshlet_triangles[byte_offset / 4];
        uint word1 = meshlet_triangles[(byte_offset + 2) / 4];

        uint b0 = (word0 >> ((byte_offset % 4) * 8)) & 0xFF;
        uint b1 = ((byte_offset + 1) / 4 == byte_offset / 4)
                      ? (word0 >> (((byte_offset + 1) % 4) * 8)) & 0xFF
                      : (word1 >> (((byte_offset + 1) % 4) * 8)) & 0xFF;
        uint b2 = (word1 >> (((byte_offset + 2) % 4) * 8)) & 0xFF;

        out_triangles[t] = uint3(b0, b1, b2);
    }
}

/**
 * @brief Simple lit fragment shader for meshlet rasterization.
 */
[shader("fragment")]
float4 fsmain(MeshVertexOutput input) : SV_Target0
{
    float3 light_dir = normalize(float3(0.5, 0.8, 0.6));
    float  diff      = max(0.2, dot(normalize(input.normal), light_dir));
    return float4(input.color.rgb * diff, 1.0);
}
