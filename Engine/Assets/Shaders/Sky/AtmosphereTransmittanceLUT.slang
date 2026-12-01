import lyra;
import Sky.Atmosphere;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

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

float4 compute_transmittance(float2 uv)
{
    AtmosphereParameters atmo = default_earth_atmosphere();

    float r, mu;
    uv_to_transmittance(uv, atmo.planet_radius, atmo.atmosphere_radius, r, mu);

    float3 p       = float3(0.0, r, 0.0);
    float3 sun_dir = float3(sqrt(max(0.0, 1.0 - mu * mu)), mu, 0.0);

    float3 od = integrate_optical_depth(atmo, p, sun_dir, 40);
    if (od.x > 1e8) {
        // ray intersects ground body
        return float4(0.0, 0.0, 0.0, 1.0);
    }

    return float4(compute_optical_transmittance(atmo, od), 1.0);
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target
{
    return compute_transmittance(input.uv);
}
