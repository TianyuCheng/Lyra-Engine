import lyra;
import Common.Volumetric;
import Fog.VolumetricFogCommon;

using namespace lyra;

[[lyra::binding(0, 0)]]
ConstantBuffer<VolumetricFogParams> params;
[[lyra::binding(1, 0)]]
StructuredBuffer<GPUVolumeMedium>   volumes;
[[lyra::binding(2, 0)]]
RWTexture3D<float4>                 out_media;
[[lyra::binding(3, 0)]]
RWTexture3D<float4>                 out_emission;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (any(tid >= params.grid_dim)) {
        return;
    }

    float jitter    = interleaved_gradient_noise(float2(tid.xy), params.frame_index);
    float3 world_p  = froxel_to_world_pos(tid, jitter, params);

    float3 total_sigma_s  = float3(0.0);
    float  total_sigma_t  = 0.0;
    float3 total_emission = float3(0.0);
    float  weighted_g     = 0.0;

    // 1. Optional global height fog fallback from feature settings
    if (params.global_density > 0.0) {
        float height_delta = max(0.0, world_p.y - params.base_height);
        float sigma_t      = params.global_density * exp(-params.height_falloff * height_delta);
        float3 sigma_s     = params.global_albedo * sigma_t;
        total_sigma_s += sigma_s;
        total_sigma_t += sigma_t;
        weighted_g    += params.global_g * sigma_t;
    }

    // 2. Scene VolumeMedium primitives
    uint count = min(params.volume_count, 256u);
    for (uint i = 0u; i < count; ++i) {
        float3 sigma_s  = float3(0.0);
        float  sigma_t  = 0.0;
        float3 emission = float3(0.0);
        float  g        = 0.0;
        evaluate_volume_medium(volumes[i], world_p, sigma_s, sigma_t, emission, g);

        total_sigma_s  += sigma_s;
        total_sigma_t  += sigma_t;
        total_emission += emission;
        weighted_g     += g * sigma_t;
    }

    float avg_g = total_sigma_t > 1e-6 ? (weighted_g / total_sigma_t) : 0.0;

    out_media[tid]    = float4(total_sigma_s, total_sigma_t);
    out_emission[tid] = float4(total_emission, avg_g);
}
