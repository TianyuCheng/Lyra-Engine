import lyra;
import Fog.VolumetricFogCommon;

[[lyra::binding(0, 0)]]
ConstantBuffer<VolumetricFogParams> params;
[[lyra::binding(1, 0)]]
Texture3D<float4>                   in_light;
[[lyra::binding(2, 0)]]
RWTexture3D<float4>                 out_accum;

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    if (any(tid.xy >= params.grid_dim.xy)) {
        return;
    }

    float3 accum_radiance      = float3(0.0);
    float  accum_transmittance = 1.0;

    for (uint z = 0u; z < params.grid_dim.z; ++z) {
        uint3  coord     = uint3(tid.xy, z);
        float4 light_ext = in_light.Load(int4(coord, 0));
        float3 in_scat   = max(light_ext.rgb, float3(0.0));
        float  sigma_t   = max(light_ext.a, 0.0);

        float step_len            = froxel_slice_thickness(coord, params);
        float slice_transmittance = exp(-sigma_t * step_len);

        // Exact Beer-Lambert slice integration
        float3 slice_scatter = sigma_t > 1e-5
                                   ? (in_scat * (1.0 - slice_transmittance) / sigma_t)
                                   : (in_scat * step_len);

        accum_radiance      += accum_transmittance * slice_scatter;
        accum_transmittance *= slice_transmittance;

        out_accum[coord] = float4(accum_radiance, accum_transmittance);
    }
}
