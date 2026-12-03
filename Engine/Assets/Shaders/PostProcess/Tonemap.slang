import lyra;
import Common.Tonemapping;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

struct TonemapParams
{
    float exposure;
    float bloom_intensity;   // bloom multiplier
    uint  use_auto_exposure; // 0 = manual, 1 = read from exposure_texture
    uint  _pad;
};

[[lyra::immediates]]
ConstantBuffer<TonemapParams> params;

[[lyra::binding(0, 0)]]
Texture2D<float4> hdr_texture;

[[lyra::binding(1, 0)]]
SamplerState linear_sampler;

[[lyra::binding(2, 0)]]
Texture2D<float4> bloom_texture;

[[lyra::binding(3, 0)]]
Texture2D<float4> exposure_texture;

// -----------------------------------------------------------------------------
// Compile-time Tonemap Operator Dispatch
// -----------------------------------------------------------------------------

public interface ITonemapOperator
{
    public static float3 apply(float3 color);
};

public struct ACESTonemap : ITonemapOperator
{
    public static float3 apply(float3 color) { return tonemap_aces_film(color); }
};

public struct ReinhardTonemap : ITonemapOperator
{
    public static float3 apply(float3 color) { return tonemap_reinhard(color); }
};

public struct AgXTonemap : ITonemapOperator
{
    public static float3 apply(float3 color) { return tonemap_agx(color); }
};

public struct Uncharted2Tonemap : ITonemapOperator
{
    public static float3 apply(float3 color) { return tonemap_uncharted2(color); }
};

public struct NoneTonemap : ITonemapOperator
{
    public static float3 apply(float3 color) { return color; }
};

float4 evaluate_tonemap<TOp : ITonemapOperator>(VertexOutput input)
{
    float4 hdr_sample   = hdr_texture.Sample(linear_sampler, input.uv);
    float3 bloom_sample = bloom_texture.Sample(linear_sampler, input.uv).rgb;

    // Composite bloom in linear HDR space before tonemapping
    float3 hdr_color = hdr_sample.rgb + bloom_sample * params.bloom_intensity;

    // Determine exposure scale
    float exposure = max(params.exposure, 0.001);
    if (params.use_auto_exposure != 0) {
        float auto_scale = exposure_texture.Load(int3(0, 0, 0)).r;
        if (auto_scale > 0.0) {
            exposure = auto_scale;
        }
    }

    float3 color  = hdr_color * exposure;
    float3 mapped = TOp.apply(color);
    float3 srgb   = linear_to_srgb(mapped);
    return float4(srgb, 1.0);
}

[shader("vertex")]
VertexOutput vsmain(uint vertex_id : SV_VertexID)
{
    static const float2 quad_vertices[6] = {
        float2(-1.0, -1.0),
        float2( 1.0, -1.0),
        float2( 1.0,  1.0),
        float2(-1.0, -1.0),
        float2( 1.0,  1.0),
        float2(-1.0,  1.0)
    };

    float2 p = quad_vertices[vertex_id];

    VertexOutput output;
    output.position = float4(p, 0.0, 1.0);
    output.uv       = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return output;
}

[shader("fragment")]
float4 fs_aces(VertexOutput input) : SV_Target
{
    return evaluate_tonemap<ACESTonemap>(input);
}

[shader("fragment")]
float4 fs_reinhard(VertexOutput input) : SV_Target
{
    return evaluate_tonemap<ReinhardTonemap>(input);
}

[shader("fragment")]
float4 fs_agx(VertexOutput input) : SV_Target
{
    return evaluate_tonemap<AgXTonemap>(input);
}

[shader("fragment")]
float4 fs_uncharted2(VertexOutput input) : SV_Target
{
    return evaluate_tonemap<Uncharted2Tonemap>(input);
}

[shader("fragment")]
float4 fs_none(VertexOutput input) : SV_Target
{
    return evaluate_tonemap<NoneTonemap>(input);
}
