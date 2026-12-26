module Toon;

import lyra;
import Common.MaterialShader;
import Common.SphericalHarmonics;

public struct ToonParams
{
    public float4 base_color;     // rgb = albedo tint, a = opacity
    public float4 shadow_color;   // rgb = 1st cel shadow tint, a = deep shadow multiplier
    public float4 specular_color; // rgb = specular/angel-ring tint, a = specular intensity
    public float4 rim_color;      // rgb = rim light tint, a = rim intensity

    [[lyra::range(0.0, 1.0)]]  public float ramp_threshold;
    [[lyra::range(0.0, 0.5)]]  public float ramp_softness;
    [[lyra::range(0.04, 1.0)]] public float roughness;
    [[lyra::range(0.0, 1.0)]]  public float hair_anisotropy;

    [[lyra::range(0.0, 16.0)]] public float rim_power;
    [[lyra::range(0.0, 1.0)]]  public float matcap_intensity;
    [[lyra::range(0.0, 1.0)]]  public float occlusion;
    [[lyra::range(0.0, 1.0)]]  public float alpha_cutoff;

    public TextureHandle base_color_tex; // RGB albedo, A opacity
    public TextureHandle control_tex;    // R: specular mask, G: AO/shadow bias, B: rim mask
    public TextureHandle sdf_face_tex;   // Genshin/HSR-style SDF face shadow map
    public TextureHandle matcap_tex;     // Spherical MatCap reflection texture
};

public struct ToonSurface : IMaterialSurface
{
    public float4 base_color;
    public float3 shadow_color;
    public float3 deep_shadow_color;
    public float3 specular_color;
    public float4 rim_color;
    public float3 normal;
    public float3 tangent;
    public float3 bitangent;
    public float  ramp_threshold;
    public float  ramp_softness;
    public float  deep_shadow_cutoff;
    public float  specular_intensity;
    public float  roughness;
    public float  specular_softness;
    public float  hair_anisotropy;
    public float  rim_power;
    public float  rim_threshold;
    public float  rim_softness;
    public float  rim_light_mask;
    public float  sdf_face_blend;
    public float  matcap_intensity;
    public float  occlusion;
    public float  specular_mask;
    public float  rim_mask;
    public float  sdf_left;
    public float  sdf_right;
    public float  alpha_cutoff;
    public TextureHandle matcap_tex;

    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return base_color.a; }
    public float  get_alpha_cutoff() { return alpha_cutoff; }
    public float3 get_emissive()     { return float3(0.0); }
    public float3 get_albedo_hint()  { return base_color.rgb; }
};

public struct ToonMaterial : IMaterialShader
{
    public typedef ToonParams  Params;
    public typedef ToonSurface Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, ToonParams params) {}

    public static ToonSurface evaluate_surface(SurfaceInput input, ToonParams params)
    {
        float4 albedo_sample  = sample_material_tex2d(params.base_color_tex, input, float4(1.0));
        float4 control_sample = sample_material_tex2d(params.control_tex, input, float4(1.0, 0.5, 1.0, 1.0));

        float3 N     = normalize(input.normal);
        float3 T_raw = input.tangent.xyz;
        if (dot(T_raw, T_raw) < 1e-6) {
            T_raw = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
        }
        float3 T = normalize(T_raw - N * dot(N, T_raw));
        float3 B = cross(N, T) * (input.tangent.w < 0.0 ? -1.0 : 1.0);

        ToonSurface surf;
        surf.base_color         = params.base_color * albedo_sample;
        surf.shadow_color       = surf.base_color.rgb * params.shadow_color.rgb;
        surf.deep_shadow_color  = surf.shadow_color * saturate(params.shadow_color.a > 0.0 ? params.shadow_color.a : 0.55);
        surf.specular_color     = params.specular_color.rgb;
        surf.rim_color          = params.rim_color;
        surf.normal             = N;
        surf.tangent            = T;
        surf.bitangent          = B;
        surf.ramp_threshold     = params.ramp_threshold;
        surf.ramp_softness      = params.ramp_softness;
        surf.deep_shadow_cutoff = params.ramp_threshold * 0.4;
        surf.specular_intensity = params.specular_color.a;
        surf.roughness          = params.roughness;
        surf.specular_softness  = 0.04;
        surf.hair_anisotropy    = params.hair_anisotropy;
        surf.rim_power          = params.rim_power;
        surf.rim_threshold      = 0.6;
        surf.rim_softness       = 0.05;
        surf.rim_light_mask     = 0.5;
        surf.sdf_face_blend     = (params.sdf_face_tex.index != INVALID_TEXTURE_INDEX) ? 1.0 : 0.0;
        surf.matcap_intensity   = params.matcap_intensity;
        surf.occlusion          = saturate(params.occlusion * control_sample.g * 2.0);
        surf.specular_mask      = control_sample.r;
        surf.rim_mask           = control_sample.b;
        surf.alpha_cutoff       = params.alpha_cutoff;
        surf.matcap_tex         = params.matcap_tex;

        if (params.sdf_face_tex.index != INVALID_TEXTURE_INDEX) {
            surf.sdf_left  = sample_material_tex2d(params.sdf_face_tex, input.uv, input, float4(0.5)).r;
            surf.sdf_right = sample_material_tex2d(params.sdf_face_tex, float2(1.0 - input.uv.x, input.uv.y), input, float4(0.5)).r;
        } else {
            surf.sdf_left  = 0.5;
            surf.sdf_right = 0.5;
        }

        return surf;
    }

    public static float3 evaluate_direct(ToonSurface surf, ToonParams params, float3 V, LightSample light)
    {
        float3 N = surf.normal;
        float3 L = normalize(light.direction);
        float3 H = normalize(V + L);

        // 1. Half-Lambert + optional SDF face shadow map (Genshin/HSR style)
        float half_lambert = dot(N, L) * 0.5 + 0.5;
        float n_lit        = half_lambert * surf.occlusion * light.shadow;
        float lit_coord    = n_lit;

        if (surf.sdf_face_blend > 0.0) {
            float2 L_xz    = normalize(L.xz + float2(1e-5, 0.0));
            float  f_dot   = L_xz.y; // +Z forward in character/world space
            float  r_dot   = L_xz.x; // +X right
            float  sdf_val = (r_dot > 0.0) ? surf.sdf_right : surf.sdf_left;
            float  thresh  = (1.0 - f_dot) * 0.5;
            float  soft    = max(surf.ramp_softness, 1e-4);
            float  sdf_lit = smoothstep(thresh - soft, thresh + soft, sdf_val) * light.shadow;
            lit_coord      = lerp(n_lit, sdf_lit, surf.sdf_face_blend);
        }

        // 2. Dual-band anime cel shading (lit -> 1st shadow -> 2nd deep shadow)
        float  soft       = max(surf.ramp_softness, 1e-4);
        float  band1      = smoothstep(surf.ramp_threshold - soft, surf.ramp_threshold + soft, lit_coord);
        float  band2      = smoothstep(surf.deep_shadow_cutoff - soft, surf.deep_shadow_cutoff + soft, lit_coord);
        float3 shadow_mix = lerp(surf.deep_shadow_color, surf.shadow_color, band2);
        float3 diffuse_term = lerp(shadow_mix, surf.base_color.rgb, band1);

        // 3. Stylized cel specular + Kajiya-Kay hair angel ring
        float shininess = exp2(10.0 * (1.0 - clamp(surf.roughness, 0.04, 1.0)) + 1.0);
        float spec_soft = max(surf.specular_softness, 1e-4);

        float ndoth    = max(dot(N, H), 0.0);
        float spec_iso = smoothstep(0.5 - spec_soft, 0.5 + spec_soft, pow(ndoth, shininess));

        float  tdotH     = dot(surf.bitangent, H);
        float  sinTH     = sqrt(max(0.0, 1.0 - tdotH * tdotH));
        float  spec_hair = smoothstep(0.5 - spec_soft, 0.5 + spec_soft, pow(sinTH, shininess * 0.5));

        float  spec_factor = lerp(spec_iso, spec_hair, saturate(surf.hair_anisotropy));
        float3 spec_term   = surf.specular_color * (spec_factor * surf.specular_intensity * surf.specular_mask * band1);

        // 4. Light-aware Fresnel rim light
        float  fresnel    = pow(1.0 - saturate(dot(N, V)), max(surf.rim_power, 0.1));
        float  rim_soft   = max(surf.rim_softness, 1e-4);
        float  rim_step   = smoothstep(surf.rim_threshold - rim_soft, surf.rim_threshold + rim_soft, fresnel);
        float  light_gate = lerp(1.0, saturate(dot(N, L) * 0.5 + 0.5), surf.rim_light_mask);
        float3 rim_term   = surf.rim_color.rgb * (surf.rim_color.a * rim_step * light_gate * surf.rim_mask * light.shadow);

        return (diffuse_term + spec_term + rim_term) * light.radiance;
    }

    public static float3 evaluate_indirect(ToonSurface surf, ToonParams params, float3 V, IBLContext ibl)
    {
        float3 diffuse_irradiance = evaluate_sh_irradiance(ibl.env_sh, surf.normal);
        if (dot(diffuse_irradiance, diffuse_irradiance) < 1e-6) {
            diffuse_irradiance = float3(max(ibl.sun_intensity * 0.15, 0.04));
        }

        float3 ambient = surf.shadow_color * diffuse_irradiance * surf.occlusion;

        float3 matcap_term = float3(0.0);
        if (surf.matcap_intensity > 0.0 && surf.matcap_tex.index != INVALID_TEXTURE_INDEX) {
            float3 up         = abs(V.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
            float3 view_right = normalize(cross(up, V));
            float3 view_up    = cross(V, view_right);
            float2 matcap_uv  = float2(dot(surf.normal, view_right), -dot(surf.normal, view_up)) * 0.5 + 0.5;

            SurfaceInput mc_si = {};
            mc_si.mip_lod          = 0.0;
            mc_si.use_explicit_lod = 1u;
            float3 matcap_sample   = sample_material_tex2d(surf.matcap_tex, matcap_uv, mc_si, float4(0.0)).rgb;
            matcap_term            = matcap_sample * surf.matcap_intensity * surf.specular_mask;
        }

        return ambient + matcap_term;
    }

    public static BSDFSample sample_bsdf(ToonSurface surf, ToonParams params, float3 V, inout uint rng_state)
    {
        rng_state = rng_state * 747796405u + 2891336453u;
        uint  w1  = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
        float u1  = float((w1 >> 22u) ^ w1) / 4294967296.0;
        rng_state = rng_state * 747796405u + 2891336453u;
        uint  w2  = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
        float u2  = float((w2 >> 22u) ^ w2) / 4294967296.0;

        float3 N  = surf.normal;
        float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
        float3 T  = normalize(cross(up, N));
        float3 B  = cross(N, T);

        float  phi      = 6.28318530718 * u1;
        float  r        = sqrt(u2);
        float  x        = r * cos(phi);
        float  y        = r * sin(phi);
        float  z        = sqrt(max(0.0, 1.0 - u2));
        float3 L        = normalize(T * x + B * y + N * z);
        float  cosTheta = max(dot(N, L), 1e-4);

        BSDFSample s;
        s.direction = L;
        s.pdf       = cosTheta / 3.14159265359;
        s.weight    = surf.base_color.rgb;
        s.is_delta  = false;
        return s;
    }
};
