import lyra;
import Fog.VolumetricFogCommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VolumetricFogParams> params;
[[lyra::binding(1, 0)]]
Texture3D<float4>                   accum_fog;
[[lyra::binding(2, 0)]]
Texture2D<float>                    depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float4>                   in_color;
[[lyra::binding(4, 0)]]
SamplerState                        linear_sampler;
[[lyra::binding(5, 0)]]
RWTexture2D<float4>                 out_color;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    float2 uv        = (float2(tid.xy) + 0.5) / max(params.screen_res, float2(1.0));
    float4 scene_col = in_color.Load(int3(tid.xy, 0));
    float  raw_depth = depth_tex.Load(int3(tid.xy, 0));

    // Convert NDC depth to linear view-space depth via inv_view_proj
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    float3 world_p = world_h.xyz / max(abs(world_h.w), 1e-6);

    float4 view_p  = mul(float4(world_p, 1.0), params.view);
    float  view_z  = abs(view_p.z);

    if (raw_depth >= 0.99999) {
        view_z = params.max_fog_distance;
    }

    float safe_n  = max(params.near_plane, 0.001);
    float safe_f  = max(params.max_fog_distance, safe_n + 0.1);
    float slice_w = saturate(log(clamp(view_z, safe_n, safe_f) / safe_n) / log(safe_f / safe_n));

    float4 fog = accum_fog.SampleLevel(linear_sampler, float3(uv, slice_w), 0.0);
    out_color[tid.xy] = float4(scene_col.rgb * fog.a + fog.rgb, scene_col.a);
}
