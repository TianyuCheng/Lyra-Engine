module VisibilityShadingCompute;

import lyra;
import Common.Material;
import Common.ShadingModel;
import Shading.BuiltinShading;
import GPUDriven.GPUDrivenCommon;
import GPUDriven.VisibilityShadingCommon;

public struct TileShadeParams
{
    public uint bucket_offset;
    public uint width;
    public uint height;
    public uint pad0;
};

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
Texture2D<float> shadow_map;

[[lyra::binding(7, 0)]]
SamplerState shadow_sampler;

[[lyra::binding(8, 0)]]
RWTexture2D<float4> hdr_output;

[[lyra::binding(9, 0)]]
StructuredBuffer<uint> tile_coords;

[[lyra::binding(10, 0)]]
ConstantBuffer<TileShadeParams> tile_params;

public void evaluate_visibility_tile<TModel : IShadingModel>(uint3 gid, uint3 gtid)
{
    uint packed_tile = tile_coords[tile_params.bucket_offset + gid.x];
    uint tile_x      = packed_tile & 0xFFFFu;
    uint tile_y      = packed_tile >> 16u;
    uint2 pixel      = uint2(tile_x * 8u + gtid.x, tile_y * 8u + gtid.y);

    if (pixel.x >= tile_params.width || pixel.y >= tile_params.height) {
        return;
    }

    bool should_discard = false;
    float4 color = evaluate_vis_surface<TModel>(
        camera,
        vis_buffer,
        instances,
        materials,
        vertex_buffer,
        index_buffer,
        shadow_map,
        shadow_sampler,
        float2(pixel) + 0.5,
        should_discard);
    if (!should_discard) {
        hdr_output[pixel] = color;
    }
}

[shader("compute")]
[numthreads(8, 8, 1)]
public void cs_standard(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    evaluate_visibility_tile<StandardShadingModel>(gid, gtid);
}

[shader("compute")]
[numthreads(8, 8, 1)]
public void cs_clearcoat(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    evaluate_visibility_tile<ClearcoatShadingModel>(gid, gtid);
}

[shader("compute")]
[numthreads(8, 8, 1)]
public void cs_subsurface(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    evaluate_visibility_tile<SubsurfaceShadingModel>(gid, gtid);
}

[shader("compute")]
[numthreads(8, 8, 1)]
public void cs_unlit(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)
{
    evaluate_visibility_tile<UnlitShadingModel>(gid, gtid);
}
