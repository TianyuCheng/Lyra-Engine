module Unlit;

import Common.MaterialShader;

public struct UnlitParams
{
    public float4 base_color;
    public float  alpha_cutoff;
    public float3 pad0;
};

public struct UnlitSurface : IMaterialSurface
{
    public float4 color;
    public float3 normal;
    public float  alpha_cutoff;

    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return color.a; }
    public float  get_alpha_cutoff() { return alpha_cutoff; }
    public float3 get_emissive()     { return color.rgb; }
    public float3 get_albedo_hint()  { return color.rgb; }
};

public struct UnlitMaterial : IMaterialShader
{
    public typedef UnlitParams  Params;
    public typedef UnlitSurface Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, UnlitParams params) {}

    public static UnlitSurface evaluate_surface(SurfaceInput input, UnlitParams params)
    {
        UnlitSurface surf;
        surf.color        = params.base_color;
        surf.normal       = normalize(input.normal);
        surf.alpha_cutoff = params.alpha_cutoff;
        return surf;
    }

    public static float3 evaluate_direct(UnlitSurface surf, UnlitParams params, float3 V, LightSample light)
    {
        return float3(0.0);
    }

    public static float3 evaluate_indirect(UnlitSurface surf, UnlitParams params, float3 V, IBLContext ibl)
    {
        return surf.color.rgb;
    }

    public static BSDFSample sample_bsdf(UnlitSurface surf, UnlitParams params, float3 V, inout uint rng_state)
    {
        BSDFSample s;
        s.direction = surf.normal;
        s.weight    = float3(0.0);
        s.pdf       = 1.0;
        s.is_delta  = false;
        return s;
    }
};
