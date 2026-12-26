module MotionVectors;

import lyra;
import GPUDriven.GPUDrivenCommon;
import GPUDriven.VisibilityShadingCommon;

public struct MotionVectorParams
{
    public float4x4 unjittered_view_proj;
    public float4x4 unjittered_inv_view_proj;
    public float4x4 prev_view_proj;
    public float4x4 view_proj;
    public uint     width;
    public uint     height;
    public uint     pad0;
    public uint     pad1;
};

[[lyra::binding(0, 0)]]
ConstantBuffer<MotionVectorParams> params;

[[lyra::binding(1, 0)]]
Texture2D<uint2> vis_buffer;

[[lyra::binding(2, 0)]]
Texture2D<float> depth_buffer;

[[lyra::binding(3, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(4, 0)]]
ByteAddressBuffer vertex_buffer;

[[lyra::binding(5, 0)]]
ByteAddressBuffer index_buffer;

[[lyra::binding(6, 0)]]
RWTexture2D<float2> out_motion_vectors;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (tid.x >= params.width || tid.y >= params.height) {
        return;
    }

    int2   pixel       = int2(tid.xy);
    float2 screen_size = float2(float(params.width), float(params.height));
    float2 pixel_pos   = float2(pixel) + 0.5;
    float2 curr_uv     = pixel_pos / screen_size;

    uint2 vis = vis_buffer.Load(int3(pixel, 0));
    if (vis.x == 0u) {
        float  depth     = depth_buffer.Load(int3(pixel, 0));
        float2 ndc       = float2(curr_uv.x * 2.0 - 1.0, 1.0 - curr_uv.y * 2.0);
        float4 world_h   = mul(float4(ndc, depth, 1.0), params.unjittered_inv_view_proj);
        float3 world_pos = world_h.xyz / max(abs(world_h.w), 1e-6);

        float4 prev_clip = mul(float4(world_pos, 1.0), params.prev_view_proj);
        float2 prev_ndc  = prev_clip.xy / max(abs(prev_clip.w), 1e-6);
        float2 prev_uv   = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);
        out_motion_vectors[pixel] = curr_uv - prev_uv;
        return;
    }

    uint         inst_id = vis.x - 1u;
    uint         prim_id = vis.y;
    InstanceData inst    = instances[inst_id];

    uint i0 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 0u);
    uint i1 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 1u);
    uint i2 = load_vis_index(index_buffer, inst.index_byte_offset, inst.index_stride, inst.first_index + prim_id * 3u + 2u);

    float3 lp0 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i0 * 12u);
    float3 lp1 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i1 * 12u);
    float3 lp2 = vertex_buffer.Load<float3>(inst.vertex_byte_offset + i2 * 12u);

    float4 wp0 = mul(float4(lp0, 1.0), inst.model);
    float4 wp1 = mul(float4(lp1, 1.0), inst.model);
    float4 wp2 = mul(float4(lp2, 1.0), inst.model);

    float4 cp0 = mul(wp0, params.view_proj);
    float4 cp1 = mul(wp1, params.view_proj);
    float4 cp2 = mul(wp2, params.view_proj);

    float3 bary      = compute_vis_barycentrics(cp0, cp1, cp2, pixel_pos, screen_size);
    float3 local_pos = lp0 * bary.x + lp1 * bary.y + lp2 * bary.z;

    float4 curr_world = mul(float4(local_pos, 1.0), inst.model);
    float4 prev_world = mul(float4(local_pos, 1.0), inst.prev_model);

    float4 curr_clip = mul(curr_world, params.unjittered_view_proj);
    float4 prev_clip = mul(prev_world, params.prev_view_proj);

    float2 curr_ndc      = curr_clip.xy / max(abs(curr_clip.w), 1e-6);
    float2 prev_ndc      = prev_clip.xy / max(abs(prev_clip.w), 1e-6);
    float2 unjittered_uv = float2(curr_ndc.x * 0.5 + 0.5, 0.5 - curr_ndc.y * 0.5);
    float2 prev_uv       = float2(prev_ndc.x * 0.5 + 0.5, 0.5 - prev_ndc.y * 0.5);

    out_motion_vectors[pixel] = unjittered_uv - prev_uv;
}
