module VisibilityShadingCompute;

import Common.ShadingModel;
import Shading.BuiltinShading;
import GPUDriven.VisibilityShading;

public struct TileShadeParams
{
    public uint bucket_offset;
    public uint width;
    public uint height;
    public uint pad0;
};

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

    VisFullScreenOutput input;
    input.position = float4(float(pixel.x) + 0.5, float(pixel.y) + 0.5, 0.0, 1.0);
    input.uv       = (float2(pixel) + 0.5) / float2(float(tile_params.width), float(tile_params.height));

    bool   should_discard = false;
    float4 color          = evaluate_visibility_shading<TModel>(input, should_discard);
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
