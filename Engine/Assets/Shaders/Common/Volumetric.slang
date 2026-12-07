module Volumetric;

import Common.Constants;

namespace lyra
{
    public static const uint VOLUME_SHAPE_GLOBAL = 0u;
    public static const uint VOLUME_SHAPE_BOX    = 1u;
    public static const uint VOLUME_SHAPE_SPHERE = 2u;

    /**
     * @brief GPU-packed participating medium matching `lyra::GPUVolumeMedium` in `RenderVolume.h`.
     * Total size: 128 bytes.
     */
    public struct GPUVolumeMedium
    {
        public float4x4 world_to_local;
        public float4   albedo_density;      // xyz = single-scattering albedo, w = density (sigma_t)
        public float4   emission_anisotropy; // xyz = emission, w = Henyey-Greenstein g
        public float3   extents;             // half-extents for BOX; extents.x = radius for SPHERE
        public uint     shape;               // VOLUME_SHAPE_*
        public float4   falloff_params;      // x = height_falloff, y = base_height, z = edge_falloff, w = majorant
    };

    /**
     * @brief Evaluates the Henyey-Greenstein phase function.
     * @param cos_theta Dot product between incoming light direction and outgoing view direction.
     * @param g         Asymmetry parameter in [-0.99, 0.99].
     */
    public float henyey_greenstein_phase(float cos_theta, float g)
    {
        float g2    = g * g;
        float denom = max(1e-4, 1.0 + g2 - 2.0 * g * cos_theta);
        return (1.0 - g2) / (4.0 * PI * denom * sqrt(denom));
    }

    /**
     * @brief Evaluates local density factor in [0, 1] for a VolumeMedium at a world-space position.
     */
    public float evaluate_volume_density_factor(GPUVolumeMedium vol, float3 world_pos)
    {
        if (vol.shape == VOLUME_SHAPE_GLOBAL) {
            float height_delta = max(0.0, world_pos.y - vol.falloff_params.y);
            return exp(-vol.falloff_params.x * height_delta);
        }

        float3 local_pos = mul(float4(world_pos, 1.0), vol.world_to_local).xyz;

        if (vol.shape == VOLUME_SHAPE_BOX) {
            float3 safe_extents = max(vol.extents, float3(1e-4));
            float3 norm_dist    = abs(local_pos) / safe_extents;
            float  max_axis     = max(norm_dist.x, max(norm_dist.y, norm_dist.z));
            if (max_axis >= 1.0) {
                return 0.0;
            }
            float edge = vol.falloff_params.z;
            if (edge <= 1e-4) {
                return 1.0;
            }
            return smoothstep(1.0, max(0.0, 1.0 - edge), max_axis);
        }

        if (vol.shape == VOLUME_SHAPE_SPHERE) {
            float safe_radius = max(vol.extents.x, 1e-4);
            float dist_norm   = length(local_pos) / safe_radius;
            if (dist_norm >= 1.0) {
                return 0.0;
            }
            float edge = vol.falloff_params.z;
            if (edge <= 1e-4) {
                return 1.0;
            }
            return smoothstep(1.0, max(0.0, 1.0 - edge), dist_norm);
        }

        return 0.0;
    }

    /**
     * @brief Evaluates optical properties of a single GPUVolumeMedium at world_pos.
     */
    public void evaluate_volume_medium(
        GPUVolumeMedium vol,
        float3          world_pos,
        out float3      sigma_s,
        out float       sigma_t,
        out float3      emission,
        out float       anisotropy)
    {
        float factor = evaluate_volume_density_factor(vol, world_pos);
        sigma_t      = max(0.0, vol.albedo_density.w) * factor;
        sigma_s      = vol.albedo_density.xyz * sigma_t;
        emission     = vol.emission_anisotropy.xyz * factor;
        anisotropy   = vol.emission_anisotropy.w;
    }

    /**
     * @brief Importance-samples the Henyey-Greenstein phase function.
     * @param wo  Outgoing unit direction (from scatter point toward viewer).
     * @param g   Asymmetry parameter in [-0.99, 0.99].
     * @param u   2D uniform random sample in [0, 1)^2.
     * @param wi  Sampled incoming unit direction.
     * @param pdf Phase function PDF for the sampled direction.
     */
    public void sample_henyey_greenstein(
        float3     wo,
        float      g,
        float2     u,
        out float3 wi,
        out float  pdf)
    {
        float cos_theta;
        if (abs(g) < 1e-3) {
            cos_theta = 1.0 - 2.0 * u.x;
        } else {
            float sqr_term = (1.0 - g * g) / (1.0 - g + 2.0 * g * u.x);
            cos_theta      = (1.0 + g * g - sqr_term * sqr_term) / (2.0 * g);
        }

        float sin_theta = sqrt(max(0.0, 1.0 - cos_theta * cos_theta));
        float phi       = 2.0 * PI * u.y;

        // Orthonormal basis around -wo (forward direction of travel)
        float3 forward = -wo;
        float3 up      = abs(forward.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
        float3 tangent = normalize(cross(up, forward));
        float3 bitan   = cross(forward, tangent);

        wi  = normalize(tangent * (sin_theta * cos(phi)) + bitan * (sin_theta * sin(phi)) + forward * cos_theta);
        pdf = henyey_greenstein_phase(dot(forward, wi), g);
    }

    /**
     * @brief Intersects a world-space ray with a GPUVolumeMedium's bounding domain.
     * @return True if the ray overlaps [0, t_max] inside the volume.
     */
    public bool intersect_volume_bounds(
        GPUVolumeMedium vol,
        float3          ray_origin,
        float3          ray_dir,
        float           t_max,
        out float       t_enter,
        out float       t_exit)
    {
        if (vol.shape == VOLUME_SHAPE_GLOBAL) {
            t_enter = 0.0;
            t_exit  = min(t_max, 500.0);
            return t_exit > t_enter;
        }

        float3 local_o = mul(float4(ray_origin, 1.0), vol.world_to_local).xyz;
        float3 local_d = mul(ray_dir, (float3x3)vol.world_to_local);

        if (vol.shape == VOLUME_SHAPE_BOX) {
            float3 safe_d  = float3(
                abs(local_d.x) > 1e-7 ? local_d.x : 1e-7,
                abs(local_d.y) > 1e-7 ? local_d.y : 1e-7,
                abs(local_d.z) > 1e-7 ? local_d.z : 1e-7);
            float3 inv_d   = 1.0 / safe_d;
            float3 t0      = (-vol.extents - local_o) * inv_d;
            float3 t1      = (vol.extents - local_o) * inv_d;
            float3 t_small = min(t0, t1);
            float3 t_big   = max(t0, t1);
            t_enter        = max(0.0, max(t_small.x, max(t_small.y, t_small.z)));
            t_exit         = min(t_max, min(t_big.x, min(t_big.y, t_big.z)));
            return t_exit > t_enter;
        }

        if (vol.shape == VOLUME_SHAPE_SPHERE) {
            float r = max(vol.extents.x, 1e-4);
            float a = dot(local_d, local_d);
            float b = 2.0 * dot(local_o, local_d);
            float c = dot(local_o, local_o) - r * r;
            float disc = b * b - 4.0 * a * c;
            if (disc <= 0.0 || a <= 1e-8) {
                t_enter = 0.0;
                t_exit  = 0.0;
                return false;
            }
            float sqrt_disc = sqrt(disc);
            t_enter         = max(0.0, (-b - sqrt_disc) / (2.0 * a));
            t_exit          = min(t_max, (-b + sqrt_disc) / (2.0 * a));
            return t_exit > t_enter;
        }

        t_enter = 0.0;
        t_exit  = 0.0;
        return false;
    }

    /**
     * @brief Evaluates combined optical properties across all active GPUVolumeMedium entries at world_pos.
     */
    public void evaluate_total_medium_at(
        StructuredBuffer<GPUVolumeMedium> volumes,
        uint                              volume_count,
        float3                            world_pos,
        out float3                        total_sigma_s,
        out float                         total_sigma_t,
        out float3                        total_emission,
        out float                         avg_g)
    {
        total_sigma_s  = float3(0.0);
        total_sigma_t  = 0.0;
        total_emission = float3(0.0);
        float weighted_g = 0.0;

        uint count = min(volume_count, 256u);
        for (uint i = 0u; i < count; ++i) {
            float3 s;
            float  t;
            float3 e;
            float  g;
            evaluate_volume_medium(volumes[i], world_pos, s, t, e, g);
            total_sigma_s  += s;
            total_sigma_t  += t;
            total_emission += e;
            weighted_g     += g * t;
        }

        avg_g = total_sigma_t > 1e-6 ? (weighted_g / total_sigma_t) : 0.0;
    }
}
