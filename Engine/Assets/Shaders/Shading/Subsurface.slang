module Subsurface;

import Common.MaterialShader;

public struct SubsurfaceParams
{
    public float4 base_color;
    public float3 subsurface_color;
    public float  roughness;
    public float  subsurface_radius;
    public float  occlusion;
    public float  alpha_cutoff;
    public float  pad0;
};

public struct SubsurfaceMaterial : IMaterialShader
{
    public typedef SubsurfaceParams Params;
    public typedef PBRSurface       Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, SubsurfaceParams params) {}

    public static PBRSurface evaluate_surface(SurfaceInput input, SubsurfaceParams params)
    {
        PBRSurface surf;
        surf.base_color           = params.base_color;
        surf.normal               = normalize(input.normal);
        surf.emissive             = float3(0.0);
        surf.metallic             = 0.0;
        surf.roughness            = max(params.roughness, 0.1);
        surf.occlusion            = params.occlusion;
        surf.alpha_cutoff         = params.alpha_cutoff;
        surf.clear_coat           = 0.0;
        surf.clear_coat_roughness = 0.04;
        return surf;
    }

    public static float3 evaluate_direct(PBRSurface surf, SubsurfaceParams params, float3 V, LightSample light)
    {
        return evaluate_pbr_direct(surf, V, light);
    }

    public static float3 evaluate_indirect(PBRSurface surf, SubsurfaceParams params, float3 V, IBLContext ibl)
    {
        return evaluate_pbr_indirect(surf, V, ibl);
    }

    public static BSDFSample sample_bsdf(PBRSurface surf, SubsurfaceParams params, float3 V, inout uint rng_state)
    {
        return sample_pbr_bsdf(surf, V, rng_state);
    }
};
