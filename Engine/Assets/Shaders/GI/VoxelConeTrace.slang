import lyra;
import Common.Packing;
import GI.VoxelGICommon;

struct ConeTracePush
{
    uint cascade_index;
    uint has_normal_tex;
    uint _pad1;
    uint _pad2;
};

[[lyra::immediates]]
ConstantBuffer<ConeTracePush> push;

[[lyra::binding(0, 0)]]
ConstantBuffer<VoxelGIParams> params;
[[lyra::binding(1, 0)]]
Texture2D<float>              depth_tex;
[[lyra::binding(2, 0)]]
SamplerState                  linear_sampler;
[[lyra::binding(3, 0)]]
Texture3D<float4>             aniso_px;
[[lyra::binding(4, 0)]]
Texture3D<float4>             aniso_nx;
[[lyra::binding(5, 0)]]
Texture3D<float4>             aniso_py;
[[lyra::binding(6, 0)]]
Texture3D<float4>             aniso_ny;
[[lyra::binding(7, 0)]]
Texture3D<float4>             aniso_pz;
[[lyra::binding(8, 0)]]
Texture3D<float4>             aniso_nz;
[[lyra::binding(9, 0)]]
RWTexture2D<float4>           rw_gi_accum;
[[lyra::binding(10, 0)]]
Texture2D<float4>             normal_tex;

static const float3 k_diffuse_dirs[6] = {
    float3( 0.000000,  1.000000,  0.000000),
    float3( 0.000000,  0.500000,  0.866025),
    float3( 0.823639,  0.500000,  0.267617),
    float3( 0.509037,  0.500000, -0.700629),
    float3(-0.509037,  0.500000, -0.700629),
    float3(-0.823639,  0.500000,  0.267617)
};

static const float k_diffuse_weights[6] = {
    0.25, 0.15, 0.15, 0.15, 0.15, 0.15
};

float3 reconstruct_world_pos(int2 pix, float raw_depth)
{
    float2 uv      = (float2(pix) + 0.5) / max(params.screen_res, float2(1.0));
    float2 ndc     = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    float4 world_h = mul(float4(ndc, raw_depth, 1.0), params.inv_view_proj);
    return world_h.xyz / max(abs(world_h.w), 1e-6);
}

float3 reconstruct_world_normal(int2 pix, uint2 screen_dim, float3 world_p, float3 view_dir)
{
    int2 px_r = int2(min(uint(pix.x + 1), screen_dim.x - 1u), pix.y);
    int2 px_d = int2(pix.x, min(uint(pix.y + 1), screen_dim.y - 1u));

    float dr = depth_tex.Load(int3(px_r, 0));
    float dd = depth_tex.Load(int3(px_d, 0));

    float3 pr = (dr < 0.99999 && dr > 0.0) ? reconstruct_world_pos(px_r, dr) : world_p;
    float3 pd = (dd < 0.99999 && dd > 0.0) ? reconstruct_world_pos(px_d, dd) : world_p;

    float3 dpdx = pr - world_p;
    float3 dpdy = pd - world_p;
    float3 n    = cross(dpdy, dpdx);
    float  len2 = dot(n, n);
    if (len2 < 1e-10) {
        return view_dir;
    }
    n *= rsqrt(len2);
    if (dot(n, view_dir) < 0.0) {
        n = -n;
    }
    return n;
}

float4 sample_aniso(float3 uvw, float3 dir, float mip_level)
{
    float3 w = dir * dir;
    float4 sx = dir.x >= 0.0 ? aniso_px.SampleLevel(linear_sampler, uvw, mip_level)
                             : aniso_nx.SampleLevel(linear_sampler, uvw, mip_level);
    float4 sy = dir.y >= 0.0 ? aniso_py.SampleLevel(linear_sampler, uvw, mip_level)
                             : aniso_ny.SampleLevel(linear_sampler, uvw, mip_level);
    float4 sz = dir.z >= 0.0 ? aniso_pz.SampleLevel(linear_sampler, uvw, mip_level)
                             : aniso_nz.SampleLevel(linear_sampler, uvw, mip_level);
    return w.x * sx + w.y * sy + w.z * sz;
}

float4 trace_cone(float3 origin, float3 dir, float tan_half_angle, float4 origin_size, uint res, float max_dist)
{
    float  voxel_size = max(origin_size.w, 1e-4);
    float  extent     = voxel_size * float(res);
    float3 inv_extent = 1.0 / extent;

    // Anisotropic volumes have resolution (res / 2), so mip 0 has voxel size 2 * voxel_size
    float base_aniso_voxel = voxel_size * 2.0;

    float3 accum_rgb = float3(0.0);
    float  accum_a   = 0.0;

    float t = voxel_size * 1.5;
    for (int step = 0; step < 32; ++step) {
        if (accum_a >= 0.98 || t > max_dist) {
            break;
        }

        float3 p   = origin + dir * t;
        float3 uvw = (p - origin_size.xyz) * inv_extent;
        if (any(uvw < float3(0.0)) || any(uvw > float3(1.0))) {
            break;
        }

        float diameter = max(base_aniso_voxel, 2.0 * t * tan_half_angle);
        float mip      = max(0.0, log2(diameter / base_aniso_voxel));

        float4 sample_val = sample_aniso(uvw, dir, mip);
        float  one_minus_a = 1.0 - accum_a;
        accum_rgb += one_minus_a * sample_val.rgb;
        accum_a   += one_minus_a * sample_val.a;

        t += max(diameter * 0.5, voxel_size);
    }

    return float4(accum_rgb, accum_a);
}

[shader("compute")]
[numthreads(8, 8, 1)]
void csmain(uint3 tid : SV_DispatchThreadID)
{
    uint2 screen_dim = uint2(params.screen_res);
    if (tid.x >= screen_dim.x || tid.y >= screen_dim.y) {
        return;
    }

    if (push.cascade_index == 0u) {
        rw_gi_accum[tid.xy] = float4(0.0);
    }

    float raw_depth = depth_tex.Load(int3(tid.xy, 0));
    if (raw_depth >= 0.99999 || raw_depth <= 0.0) {
        return;
    }

    float3 world_p  = reconstruct_world_pos(int2(tid.xy), raw_depth);
    float3 view_dir = normalize(params.camera_pos_trace.xyz - world_p);
    float3 normal   = push.has_normal_tex != 0u
                        ? normalize(oct_decode(normal_tex.Load(int3(tid.xy, 0)).rg))
                        : reconstruct_world_normal(int2(tid.xy), screen_dim, world_p, view_dir);

    float4 origin_size = params.cascade_origin_size[push.cascade_index];
    float  voxel_size  = origin_size.w;

    // Build orthonormal tangent basis around surface normal
    float3 up      = abs(normal.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(up, normal));
    float3 bitan   = cross(normal, tangent);

    float3 ray_origin = world_p + normal * (voxel_size * params.normal_offset);
    float  max_dist   = params.camera_pos_trace.w;

    // Diffuse hemisphere cones (~60 deg full angle -> tan(30 deg) = 0.57735)
    float3 diffuse_gi = float3(0.0);
    float  avg_alpha  = 0.0;
    uint   cone_count = min(params.diffuse_cones, 6u);
    float  weight_sum = 0.0;
    for (uint i = 0u; i < cone_count; ++i) {
        float3 local_d = k_diffuse_dirs[i];
        float3 world_d = normalize(tangent * local_d.x + normal * local_d.y + bitan * local_d.z);
        float4 cone    = trace_cone(ray_origin, world_d, 0.57735, origin_size, params.clipmap_res, max_dist);
        diffuse_gi    += cone.rgb * k_diffuse_weights[i];
        avg_alpha     += cone.a * k_diffuse_weights[i];
        weight_sum    += k_diffuse_weights[i];
    }
    if (weight_sum > 0.0) {
        diffuse_gi /= weight_sum;
        avg_alpha  /= weight_sum;
    }
    // Energy-conserving Lambertian indirect bounce with subtle near-field cone occlusion
    // so corners retain contact shadow depth
    float contact_ao = 1.0 - saturate(avg_alpha) * 0.35;
    diffuse_gi *= (0.14 * contact_ao * params.diffuse_intensity);

    // Optional specular cone along reflection vector
    float3 specular_gi = float3(0.0);
    if (params.enable_specular != 0u && params.specular_intensity > 0.0) {
        float3 refl_dir  = reflect(-view_dir, normal);
        float4 spec_cone = trace_cone(ray_origin, refl_dir, 0.15, origin_size, params.clipmap_res, max_dist);
        specular_gi      = spec_cone.rgb * (0.06 * params.specular_intensity);
    }

    // Finest-to-coarsest cascade compositing: coarser cascades only fill what finer cascades missed
    float4 prev   = rw_gi_accum[tid.xy];
    float  remain = saturate(1.0 - prev.a);
    float3 gi_c   = diffuse_gi + specular_gi;
    rw_gi_accum[tid.xy] = float4(prev.rgb + remain * gi_c, saturate(prev.a + remain * avg_alpha));
}
