import lyra;
import Common.Constants;
import Common.Lighting;
import Common.Volumetric;
import Fog.VolumetricFogCommon;

using namespace lyra;

[[lyra::binding(0, 0)]]
ConstantBuffer<VolumetricFogParams> params;
[[lyra::binding(1, 0)]]
Texture3D<float4>                   in_media;
[[lyra::binding(2, 0)]]
Texture3D<float4>                   in_emission;
[[lyra::binding(3, 0)]]
Texture3D<float4>                   prev_light;
[[lyra::binding(4, 0)]]
SamplerState                        linear_sampler;
[[lyra::binding(5, 0)]]
StructuredBuffer<LightData>         lights;
[[lyra::binding(6, 0)]]
RWTexture3D<float4>                 out_light;
[[lyra::binding(7, 0)]]
Texture2D<float4>                   cloud_shadow_map;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (any(tid >= params.grid_dim)) {
        return;
    }

    float4 media    = in_media.Load(int4(tid, 0));
    float4 em_g     = in_emission.Load(int4(tid, 0));
    float3 sigma_s  = media.rgb;
    float  sigma_t  = media.a;
    float3 emission = em_g.rgb;
    float  g        = em_g.a;

    float3 world_p  = froxel_to_world_pos(tid, 0.5, params);
    float3 view_dir = normalize(world_p - params.camera_pos);

    float3 in_scatter = emission;

    if (sigma_t > 1e-6 && any(sigma_s > 1e-6)) {
        // 1. Directional sun light (attenuated by directional cloud shadow map when active)
        if (params.sun_intensity > 0.0) {
            float cloud_vis = 1.0;
            if (params.has_cloud_shadow) {
                float4 cs_clip = mul(float4(world_p, 1.0), params.cloud_light_view_proj);
                if (abs(cs_clip.w) > 1e-5) {
                    float3 cs_ndc = cs_clip.xyz / cs_clip.w;
                    float2 cs_uv  = float2(cs_ndc.x * 0.5 + 0.5, 0.5 - cs_ndc.y * 0.5);
                    if (all(cs_uv >= 0.0) && all(cs_uv <= 1.0)) {
                        cloud_vis = cloud_shadow_map.SampleLevel(linear_sampler, cs_uv, 0.0).r;
                    }
                }
            }
            float cos_theta = dot(view_dir, params.sun_dir);
            float phase     = henyey_greenstein_phase(cos_theta, g);
            in_scatter += sigma_s * params.sun_color * params.sun_intensity * cloud_vis * phase;
        }

        // 2. Local point / spot lights
        uint dir_count   = params.dir_light_count;
        uint local_count = min(params.local_light_count, 64u);
        for (uint i = 0u; i < local_count; ++i) {
            LightData      l = lights[dir_count + i];
            EvaluatedLight eval;
            if (evaluate_analytical_light(l, world_p, eval) && any(eval.radiance > 0.0)) {
                float cos_theta = dot(view_dir, eval.direction);
                float phase     = henyey_greenstein_phase(cos_theta, g);
                in_scatter += sigma_s * eval.radiance * phase;
            }
        }

        // 3. Ambient isotropic sky contribution
        in_scatter += sigma_s * params.ambient_color * params.ambient_intensity * (0.25 * INV_PI);
    }

    float4 current = float4(in_scatter, sigma_t);

    // 4. Temporal reprojection with previous frame's lighting froxel buffer
    if (params.history_valid && params.temporal_blend > 0.0) {
        float3 prev_uvw = world_pos_to_froxel_uvw(
            world_p,
            params.prev_view_proj,
            params.near_plane,
            params.max_fog_distance,
            params.grid_dim.z);
        if (all(prev_uvw >= 0.0) && all(prev_uvw <= 1.0)) {
            float4 history = prev_light.SampleLevel(linear_sampler, prev_uvw, 0.0);
            current        = lerp(current, history, params.temporal_blend);
        }
    }

    out_light[tid] = current;
}
