import lyra;

struct ShadowCascadeData
{
    float4x4 light_view_proj;
    float4   light_pos_and_range; // xyz = light position, w = light range
};

[[lyra::binding(0, 0)]]
ConstantBuffer<ShadowCascadeData> cascade_data;

[[lyra::binding(0, 1)]]
ByteAddressBuffer vertex_buffer;

struct InstanceData
{
    float4x4 model;
    uint     position_offset;
    uint     padding0;
    uint     padding1;
    uint     padding2;
};

[[lyra::immediates]]
ConstantBuffer<InstanceData> instance_data;

struct VertexOutput
{
    float4 position : SV_Position;
};

struct PointVertexOutput
{
    float4 position  : SV_Position;
    float3 world_pos : TEXCOORD0;
};

[shader("vertex")]
VertexOutput vsmain(uint vertex_id : SV_VertexID)
{
    VertexOutput output;
    float3 position = vertex_buffer.Load<float3>(instance_data.position_offset + vertex_id * 12);
    float4 world_pos = mul(float4(position, 1.0), instance_data.model);
    output.position  = mul(world_pos, cascade_data.light_view_proj);
    return output;
}

[shader("fragment")]
void fsmain()
{
}

[shader("vertex")]
PointVertexOutput vs_point(uint vertex_id : SV_VertexID)
{
    PointVertexOutput output;
    float3 position  = vertex_buffer.Load<float3>(instance_data.position_offset + vertex_id * 12);
    float4 world_pos = mul(float4(position, 1.0), instance_data.model);
    output.position  = mul(world_pos, cascade_data.light_view_proj);
    output.world_pos = world_pos.xyz;
    return output;
}

[shader("fragment")]
float fs_point(PointVertexOutput input) : SV_Target0
{
    float dist  = length(input.world_pos - cascade_data.light_pos_and_range.xyz);
    float range = max(cascade_data.light_pos_and_range.w, 1e-4);
    return saturate(dist / range);
}
