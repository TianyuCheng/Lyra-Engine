import lyra;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

struct VignetteParams
{
    float4 color_intensity;
    float2 center;
    float  radius;
    float  smoothness;
    float  roundness;
    float  aspect;
    float2 padding;
};

[[lyra::immediates]]
ConstantBuffer<VignetteParams> params;

[[lyra::binding(0, 0)]]
Texture2D<float4> input_texture;

[[lyra::binding(1, 0)]]
SamplerState linear_sampler;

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
float4 fsmain(VertexOutput input) : SV_Target
{
    float4 src = input_texture.SampleLevel(linear_sampler, input.uv, 0.0);

    float intensity = params.color_intensity.w;
    if (intensity <= 0.0) {
        return src;
    }

    // Offset from vignette center in [-1, 1] space, with optional aspect-ratio correction.
    float2 offset = (input.uv - params.center) * 2.0;
    offset.x *= lerp(1.0, params.aspect, saturate(params.roundness));

    float dist  = length(offset);
    float inner = max(0.0, params.radius * (1.0 - saturate(params.smoothness)));
    float outer = max(inner + 1e-4, params.radius + saturate(params.smoothness) * 0.5);

    float falloff = smoothstep(inner, outer, dist);
    float factor  = saturate(falloff * intensity);

    float3 result = lerp(src.rgb, params.color_intensity.xyz, factor);
    return float4(result, src.a);
}
