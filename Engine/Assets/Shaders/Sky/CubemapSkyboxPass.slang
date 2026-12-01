import lyra;
import Common.Tonemapping;

struct VertexOutput
{
    float4 position : SV_Position;
    float3 ray_dir  : TEXCOORD0;
};

struct CubemapSkyboxUniform
{
    float4x4 inv_proj;
    float4x4 inv_view;
    float4   camera_pos_and_exposure;
    float4   rotation_and_pad; // x = rotation (radians)

    property float3 camera_pos { get { return camera_pos_and_exposure.xyz; } }
    property float  exposure   { get { return camera_pos_and_exposure.w; } }
    property float  rotation   { get { return rotation_and_pad.x; } }
};

[[lyra::binding(0, 0)]]
ConstantBuffer<CubemapSkyboxUniform> cubemap_cb;

[[lyra::binding(1, 0)]]
TextureCube<float4> skybox_cubemap;

[[lyra::binding(2, 0)]]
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
    output.position = float4(p, 0.999999, 1.0);

    float4 p_far_view  = mul(float4(p, 1.0, 1.0), cubemap_cb.inv_proj);
    p_far_view        /= p_far_view.w;
    float3 p_far_world = mul(float4(p_far_view.xyz, 1.0), cubemap_cb.inv_view).xyz;

    output.ray_dir = normalize(p_far_world - cubemap_cb.camera_pos);
    return output;
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target
{
    float3 dir = normalize(input.ray_dir);

    float angle = cubemap_cb.rotation;
    if (abs(angle) > 1e-6) {
        float c = cos(angle);
        float s = sin(angle);
        dir     = float3(dir.x * c - dir.z * s, dir.y, dir.x * s + dir.z * c);
    }

    float3 color = skybox_cubemap.SampleLevel(linear_sampler, dir, 0.0).rgb * cubemap_cb.exposure;
    color        = tonemap_aces_film(color);

    return float4(color, 1.0);
}
