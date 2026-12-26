module VisibilityGBuffer;

import lyra;
import Common.Frame;
import Common.Material;
import Common.MaterialShader;
import GPUDriven.GPUDrivenCommon;
import GPUDriven.VisibilityShadingCommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VisCameraData> camera;

[[lyra::binding(1, 0)]]
Texture2D<uint2> vis_buffer;

[[lyra::binding(2, 0)]]
StructuredBuffer<InstanceData> instances;

[[lyra::binding(3, 0)]]
StructuredBuffer<MaterialParams> materials;

[[lyra::binding(4, 0)]]
ByteAddressBuffer vertex_buffer;

[[lyra::binding(5, 0)]]
ByteAddressBuffer index_buffer;

[[lyra::binding(6, 0)]]
ConstantBuffer<FrameUniforms> frame;

[[lyra::binding(0, 1)]]
ByteAddressBuffer material_params;

public struct VisGBufferVertexOutput
{
    public float4 position : SV_Position;
};

public VisGBufferVertexOutput vis_gbuffer_vsmain(uint vertex_id)
{
    static const float2 positions[3] = {
        float2(-1.0, -1.0),
        float2( 3.0, -1.0),
        float2(-1.0,  3.0),
    };

    VisGBufferVertexOutput output;
    output.position = float4(positions[vertex_id], 0.0, 1.0);
    return output;
}

public VisGBufferOutput evaluate_visibility_gbuffer_material<TMat : IMaterialShader>(VisGBufferVertexOutput input)
{
    return evaluate_vis_gbuffer<TMat>(
        camera,
        frame,
        vis_buffer,
        instances,
        materials,
        material_params,
        vertex_buffer,
        index_buffer,
        input.position.xy);
}
