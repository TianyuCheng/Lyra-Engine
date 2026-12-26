import lyra;
import Sky.Clouds;

struct CloudShadowUniform
{
    float4x4 inv_light_view_proj;
    float4   sun_dir_and_strength;    // xyz = direction toward sun, w = shadow_strength
    float4   cloud_altitudes;         // x = bottom_km, y = top_km, z = planet_radius_km, w = shadow_res
    float4   cloud_density_and_shape; // x = coverage, y = density_scale, z = cloud_type, w = shape_scale
    float4   cloud_wind_and_time;     // xyz = wind_dir, w = time
    float4   cloud_wind_params;       // x = wind_speed, y = height_shear, z = curl_strength, w = unused
};

[[lyra::binding(0, 0)]]
ConstantBuffer<CloudShadowUniform> shadow_cb;
[[lyra::binding(1, 0)]]
RWTexture2D<float4>                out_shadow_map;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint res = uint(shadow_cb.cloud_altitudes.w);
    if (tid.x >= res || tid.y >= res) {
        return;
    }

    float2 uv  = (float2(tid.xy) + 0.5) / float(max(res, 1u));
    float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);

    // Unproject shadow texel onto near plane in world meters, then convert to km
    float4 world_h     = mul(float4(ndc, 0.0, 1.0), shadow_cb.inv_light_view_proj);
    float3 world_m     = world_h.xyz / max(abs(world_h.w), 1e-6);
    float  planet_r    = shadow_cb.cloud_altitudes.z;
    float3 ray_origin  = world_m * 0.001 + float3(0.0, planet_r, 0.0);
    float3 sun_dir     = normalize(shadow_cb.sun_dir_and_strength.xyz);

    if (sun_dir.y <= 0.02) {
        out_shadow_map[tid.xy] = float4(1.0);
        return;
    }

    float bottom_km = shadow_cb.cloud_altitudes.x;
    float top_km    = shadow_cb.cloud_altitudes.y;

    // Intersect ray_origin + t * sun_dir with horizontal cloud slab [planet_r + bottom_km, planet_r + top_km]
    float y_min = planet_r + bottom_km;
    float y_max = planet_r + top_km;
    float t0    = max(0.0, (y_min - ray_origin.y) / sun_dir.y);
    float t1    = max(t0, (y_max - ray_origin.y) / sun_dir.y);

    float march_len = min(t1 - t0, 20.0);
    if (march_len <= 1e-4) {
        out_shadow_map[tid.xy] = float4(1.0);
        return;
    }

    CloudParameters params       = default_earth_clouds();
    params.planet_radius         = planet_r;
    params.cloud_bottom_altitude = bottom_km;
    params.cloud_top_altitude    = top_km;
    params.cloud_coverage        = shadow_cb.cloud_density_and_shape.x;
    params.cloud_density_scale   = shadow_cb.cloud_density_and_shape.y;
    params.cloud_type            = shadow_cb.cloud_density_and_shape.z;
    params.shape_scale           = shadow_cb.cloud_density_and_shape.w;
    params.wind_direction        = normalize(shadow_cb.cloud_wind_and_time.xyz);
    params.time                  = shadow_cb.cloud_wind_and_time.w;
    params.wind_speed            = shadow_cb.cloud_wind_params.x;
    params.height_shear          = shadow_cb.cloud_wind_params.y;
    params.curl_strength         = shadow_cb.cloud_wind_params.z;

    const uint STEPS = 12u;
    float      dt    = march_len / float(STEPS);
    float      od    = 0.0;

    for (uint i = 0u; i < STEPS; ++i) {
        float  t = t0 + (float(i) + 0.5) * dt;
        float3 p = ray_origin + sun_dir * t;
        od      += sample_cloud_density(params, p, 1) * dt;
    }

    float strength      = max(0.0, shadow_cb.sun_dir_and_strength.w);
    float transmittance = exp(-od * strength);
    out_shadow_map[tid.xy] = float4(transmittance, transmittance, transmittance, 1.0);
}
