module Standard;

import Common.MaterialShader;

public struct StandardParams
{
    public float4        base_color;
    public float4        emissive;
    public float         metallic;
    public float         roughness;
    public float         occlusion;
    public float         alpha_cutoff;
    public float         normal_scale;
    public uint          pad0;
    public TextureHandle base_color_tex;
    public TextureHandle metallic_roughness_tex;
};

public struct StandardMaterial : IMaterialShader
{
    public typedef StandardParams Params;
    public typedef PBRSurface     Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, StandardParams params) {}

    public static PBRSurface evaluate_surface(SurfaceInput input, StandardParams params)
    {
        float4 albedo_sample = sample_material_tex2d(params.base_color_tex, input, float4(1.0));
        float4 mr_sample     = sample_material_tex2d(params.metallic_roughness_tex, input, float4(1.0));

        PBRSurface surf;
        surf.base_color           = params.base_color * albedo_sample;
        surf.normal               = normalize(input.normal);
        surf.emissive             = params.emissive.rgb;
        surf.metallic             = params.metallic * mr_sample.b;
        surf.roughness            = max(params.roughness * mr_sample.g, 0.04);
        surf.occlusion            = params.occlusion;
        surf.alpha_cutoff         = params.alpha_cutoff;
        surf.clear_coat           = 0.0;
        surf.clear_coat_roughness = 0.04;
        return surf;
    }

    public static float3 evaluate_direct(PBRSurface surf, StandardParams params, float3 V, LightSample light)
    {
        return evaluate_pbr_direct(surf, V, light);
    }

    public static float3 evaluate_indirect(PBRSurface surf, StandardParams params, float3 V, IBLContext ibl)
    {
        return evaluate_pbr_indirect(surf, V, ibl);
    }

    public static BSDFSample sample_bsdf(PBRSurface surf, StandardParams params, float3 V, inout uint rng_state)
    {
        return sample_pbr_bsdf(surf, V, rng_state);
    }
};
