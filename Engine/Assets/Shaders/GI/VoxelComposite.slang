import lyra;
import GI.VoxelGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VoxelGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>             in_color;
[[lyra::binding(2, 0)]]
Texture2D<float>              depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float4>             gi_accum;
[[lyra::binding(4, 0)]]
RWTexture2D<float4>           out_color;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    float4 scene_col = in_color.Load(int3(tid.xy, 0));
    float  raw_depth = depth_tex.Load(int3(tid.xy, 0));
    if (raw_depth >= 0.99999 || raw_depth <= 0.0) {
        out_color[tid.xy] = scene_col;
        return;
    }

    float4 gi_data = gi_accum.Load(int3(tid.xy, 0));
    // Subtle cone-traced contact AO in occluded corners + energy-conserved indirect bounce
    float  ao      = lerp(1.0, 1.0 - saturate(gi_data.a) * 0.35, 0.75);
    out_color[tid.xy] = float4(scene_col.rgb * ao + gi_data.rgb, scene_col.a);
}
