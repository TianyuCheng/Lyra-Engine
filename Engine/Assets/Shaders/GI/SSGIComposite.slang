import lyra;
import GI.SSGICommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<SSGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float4>          in_color;
[[lyra::binding(2, 0)]]
Texture2D<float>           depth_tex;
[[lyra::binding(3, 0)]]
Texture2D<float4>          ssgi_tex;
[[lyra::binding(4, 0)]]
Texture2D<float4>          albedo_tex;
[[lyra::binding(5, 0)]]
RWTexture2D<float4>        out_color;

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

    float4 ssgi = ssgi_tex.Load(int3(tid.xy, 0));
    float  ao   = saturate(ssgi.a);
    float3 gi   = max(ssgi.rgb, float3(0.0));

    float3 albedo = (params.has_albedo_tex != 0u)
                        ? albedo_tex.Load(int3(tid.xy, 0)).rgb
                        : float3(0.73);

    if (params.debug_mode == 1u) {
        out_color[tid.xy] = float4(ao, ao, ao, 1.0);
        return;
    }
    if (params.debug_mode == 2u) {
        out_color[tid.xy] = float4(gi * albedo * params.indirect_intensity, 1.0);
        return;
    }

    // Multi-bounce GTAO prevents muddy black crevices; apply gently to direct-lit scene color
    // so shadow-mapped direct light is not crushed while corners retain contact grounding.
    float3 ao_mb      = ssgi_gtao_multi_bounce(ao, albedo);
    float3 ao_factor  = lerp(float3(1.0), ao_mb, saturate(params.ao_intensity) * 0.35);
    float3 indirect   = gi * albedo * max(params.indirect_intensity, 0.0);
    float3 lit        = scene_col.rgb * ao_factor + indirect;
    out_color[tid.xy] = float4(lit, scene_col.a);
}
