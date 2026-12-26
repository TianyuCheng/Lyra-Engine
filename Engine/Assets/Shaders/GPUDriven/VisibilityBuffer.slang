module VisibilityBuffer;

import lyra;
import GPUDriven.GPUDrivenCommon;
import Common.Material;

[[lyra::binding(0, 0)]]
ConstantBuffer<VisCameraData> camera;

[[lyra::binding(1, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(2, 0)]]
ByteAddressBuffer vertex_buffer;

[[lyra::binding(3, 0)]]
ByteAddressBuffer index_buffer;

[[lyra::binding(4, 0)]]
StructuredBuffer<MaterialParams> materials;

public struct VisVertexOutput
{
    public float4 position                  : SV_Position;
    public nointerpolation uint instance_id : INSTANCE_ID;
    public nointerpolation uint prim_id     : PRIMITIVE_ID;
};

uint load_vis_index(uint byte_offset, uint index_stride, uint idx_pos)
{
    uint offset = byte_offset + idx_pos * index_stride;
    if (index_stride == 2u) {
        uint aligned = offset & ~3u;
        uint word    = index_buffer.Load<uint>(aligned);
        return (offset & 2u) != 0u ? (word >> 16u) : (word & 0xFFFFu);
    }
    return index_buffer.Load<uint>(offset);
}

[shader("vertex")]
public VisVertexOutput vsmain(uint vertex_id : SV_VertexID)
{
    VisVertexOutput output;
    uint            inst_id = asuint(camera.screen_size_params.w);
    InstanceData    inst    = instances[inst_id];

    uint   idx       = load_vis_index(inst.index_byte_offset, inst.index_stride, inst.first_index + vertex_id);
    float3 pos       = vertex_buffer.Load<float3>(inst.vertex_byte_offset + idx * 12u);
    float4 world_pos = mul(float4(pos, 1.0), inst.model);

    output.position    = mul(world_pos, camera.view_proj);
    output.instance_id = inst_id;
    output.prim_id     = vertex_id / 3u;
    return output;
}

static const uint MATERIAL_FLAG_ALPHA_TEST = 1u << 1;

[shader("fragment")]
public uint2 fsmain(VisVertexOutput input) : SV_Target0
{
    // Encode instance_id + 1 so 0 reliably represents empty sky/background pixels across all backends.
    return uint2(input.instance_id + 1u, input.prim_id);
}

[shader("fragment")]
public uint2 fsmain_alpha(VisVertexOutput input) : SV_Target0
{
    InstanceData   inst = instances[input.instance_id];
    MaterialParams mat  = materials[inst.material_id];
    if ((mat.flags & MATERIAL_FLAG_ALPHA_TEST) != 0u && mat.base_color.a < mat.alpha_cutoff) {
        discard;
    }
    return uint2(input.instance_id + 1u, input.prim_id);
}
