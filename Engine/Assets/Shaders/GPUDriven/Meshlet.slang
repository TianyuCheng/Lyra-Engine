module Meshlet;

import lyra;
import Common.Culling;
import Common.Material;
import Common.ShadingModel;
import Shading.BuiltinShading;

struct MeshletCamera
{
    float4x4       view_proj;
    float4x4       model;
    float4         frustum_planes[6];
    float4         camera_pos_fov;
    float2         screen_size;
    float          min_pixel_size;
    uint           enable_cone_culling;
    uint           num_meshlets;
    uint3          padding;
    MaterialParams material;
    float4         light_dir_intensity;
    float4         light_color_ambient;
    float4         ambient_color_pad;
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

public struct MeshVertexOutput
{
    public float4 position  : SV_Position;
    public float3 normal    : NORMAL;
    public float4 color     : COLOR0;
    public float2 uv        : TEXCOORD0;
    public float3 world_pos : TEXCOORD1;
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
            if (cull_cluster_cone(camera.camera_pos_fov.xyz, m.center, cone_axis, cone_cutoff)) {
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
        float4 world_pos = mul(camera.model, float4(vert.position, 1.0));
        out_v.position   = mul(camera.view_proj, float4(vert.position, 1.0));
        out_v.normal     = normalize(mul(camera.model, float4(vert.normal, 0.0)).xyz);
        out_v.color      = camera.material.base_color;
        out_v.uv         = vert.uv;
        out_v.world_pos  = world_pos.xyz;
        out_vertices[v]  = out_v;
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
 * @brief Generic material-aware fragment evaluation treating all IShadingModel implementations equally.
 */
public float4 evaluate_meshlet_shading<TModel : IShadingModel>(MeshVertexOutput input)
{
    // Alpha test (MaterialFlag::ALPHA_TEST = 1u << 1)
    if ((camera.material.flags & 2u) != 0u && camera.material.base_color.a < camera.material.alpha_cutoff) {
        discard;
    }

    SurfaceData surface;
    surface.world_pos   = input.world_pos;
    surface.normal      = normalize(input.normal);
    surface.uv          = input.uv;
    surface.view_dir    = normalize(camera.camera_pos_fov.xyz - input.world_pos);
    surface.base_color  = camera.material.base_color;
    surface.roughness   = camera.material.roughness;
    surface.metallic    = camera.material.metallic;
    surface.clear_coat  = camera.material.clear_coat;
    surface.custom_data = camera.material.custom_data;

    LightingContext lighting;
    lighting.sun_dir       = normalize(camera.light_dir_intensity.xyz);
    lighting.sun_color     = camera.light_color_ambient.rgb;
    lighting.sun_intensity = camera.light_dir_intensity.w;

    TModel model;
    float4 result = model.evaluate(surface, lighting);
    if ((camera.material.flags & 4u) == 0u) {
        result.rgb += surface.base_color.rgb * camera.ambient_color_pad.rgb * camera.light_color_ambient.w;
    }
    result.rgb += camera.material.emissive.rgb;
    return result;
}

/**
 * @brief Pre-built meshlet fragment entry points matching Forward.slang.
 */
[shader("fragment")]
float4 fs_standard(MeshVertexOutput input) : SV_Target0
{
    return evaluate_meshlet_shading<StandardShadingModel>(input);
}

[shader("fragment")]
float4 fs_clearcoat(MeshVertexOutput input) : SV_Target0
{
    return evaluate_meshlet_shading<ClearcoatShadingModel>(input);
}

[shader("fragment")]
float4 fs_subsurface(MeshVertexOutput input) : SV_Target0
{
    return evaluate_meshlet_shading<SubsurfaceShadingModel>(input);
}

[shader("fragment")]
float4 fs_unlit(MeshVertexOutput input) : SV_Target0
{
    return evaluate_meshlet_shading<UnlitShadingModel>(input);
}

/**
 * @brief Default meshlet fragment entry point (StandardShadingModel).
 */
[shader("fragment")]
float4 fsmain(MeshVertexOutput input) : SV_Target0
{
    return evaluate_meshlet_shading<StandardShadingModel>(input);
}
