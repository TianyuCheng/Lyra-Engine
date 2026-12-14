module MaterialShader;

import lyra;
import Common.BSDF;
import Common.Lighting;
import Common.Sampling;
import Common.SphericalHarmonics;

// Virtual upper bound for Metal Argument Buffer struct sizing; actual table capacity is controlled
// at runtime via MaterialTextureTable::init(..., capacity) and MaterialTextureTable::reserve(capacity).
public static const uint MAX_MATERIAL_TEXTURES = 65536u;
public static const uint MAX_MATERIAL_SAMPLERS = 4u;
public static const uint INVALID_TEXTURE_INDEX = 0xFFFFFFFFu;

// Bindless texture reference stored inside any IMaterialShader::Params struct.
// Automatically reflected as ShaderParamType::TEXTURE_2D (8 bytes).
public struct TextureHandle
{
    public uint index;
    public uint sampler;
};

// Engine-wide bindless material texture table (Set 2 across all renderers).
// Uses ParameterBlock so Metal encodes it as an Argument Buffer and Vulkan/SoftGPU bind it as Set 2.
public struct MaterialTextureBlock
{
    public SamplerState      linear_repeat;
    public SamplerState      linear_clamp;
    public SamplerState      nearest_repeat;
    public SamplerState      nearest_clamp;
#if defined(__TARGET_SPIRV__) || defined(__TARGET_DXIL__)
    public Texture2D<float4> textures[];
#else
    public Texture2D<float4> textures[MAX_MATERIAL_TEXTURES];
#endif
};

[[lyra::binding(0, 2)]]
public ParameterBlock<MaterialTextureBlock> material_textures;

public struct VertexAttributes
{
    public float3 position;
    public float3 normal;
    public float4 tangent;
    public float2 uv;
};

public struct GeometryContext
{
    public float4x4 model;
    public float    time;
    public uint     instance_id;
    public uint     vertex_id;
};

public struct SurfaceInput
{
    public float3 world_pos;
    public float3 normal;
    public float4 tangent;
    public float2 uv;
    public float2 duv_dx;
    public float2 duv_dy;
    public float  mip_lod;
    public uint   use_explicit_lod;
    public float3 view_dir;
    public uint   material_id;
    public float  time;
};

float4 sample_material_tex_impl(uint tex_idx, SamplerState smp, float2 uv, SurfaceInput si)
{
    if (si.use_explicit_lod != 0u) {
        return material_textures.textures[tex_idx].SampleLevel(smp, uv, si.mip_lod);
    }
    return material_textures.textures[tex_idx].SampleGrad(smp, uv, si.duv_dx, si.duv_dy);
}

// Universal texture sampling helper for all IMaterialShader implementations.
// Uses SampleGrad (Forward/Visibility/Deferred) or SampleLevel (PathTracer/SoftGPU).
public float4 sample_material_tex2d(TextureHandle h, float2 uv, SurfaceInput si, float4 fallback = float4(1.0))
{
    if (h.index == INVALID_TEXTURE_INDEX || h.index >= MAX_MATERIAL_TEXTURES) {
        return fallback;
    }

    if (h.sampler == 1u) {
        return sample_material_tex_impl(h.index, material_textures.linear_clamp, uv, si);
    }
    if (h.sampler == 2u) {
        return sample_material_tex_impl(h.index, material_textures.nearest_repeat, uv, si);
    }
    if (h.sampler == 3u) {
        return sample_material_tex_impl(h.index, material_textures.nearest_clamp, uv, si);
    }
    return sample_material_tex_impl(h.index, material_textures.linear_repeat, uv, si);
}

public float4 sample_material_tex2d(TextureHandle h, SurfaceInput si, float4 fallback = float4(1.0))
{
    return sample_material_tex2d(h, si.uv, si, fallback);
}

// Minimal engine-wide contract for any surface payload (PBR, NPR, Hair, Water, Unlit, etc.)
public interface IMaterialSurface
{
    float3 get_world_normal();
    float  get_opacity();
    float  get_alpha_cutoff();
    float3 get_emissive();
    float3 get_albedo_hint();
};

public struct LightSample
{
    public float3 direction; // surface -> light (normalized)
    public float3 radiance;  // incoming radiance (color * intensity * attenuation)
    public float  shadow;    // [0, 1] visibility factor (kept separate so NPR shaders can step/remap it)
};

public struct IBLContext
{
    public TextureCube<float4> environment_map;
    public Texture2D<float4>   brdf_lut;
    public SamplerState        sampler;
    public SH9Color            env_sh;
    public float               sun_intensity;
};

public struct BSDFSample
{
    public float3 direction;
    public float3 weight; // f * cos(theta) / pdf
    public float  pdf;
    public bool   is_delta;
};

public interface IMaterialShader
{
    // Reflected parameter struct (packed into bindless ByteAddressBuffer per material instance)
    associatedtype Params;

    // Shader-defined surface payload (PBRSurface, ToonSurface, HairSurface, etc.)
    associatedtype Surface : IMaterialSurface;

    // 1. Geometry / Vertex stage (displacement, wind, water waves; no-op if unused)
    static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, Params params);

    // 2. Surface stage (samples textures & params -> shader-defined Surface)
    static Surface evaluate_surface(SurfaceInput input, Params params);

    // 3. Direct lighting (PBR BRDF or NPR cel/ramp/rim shading)
    static float3 evaluate_direct(Surface surf, Params params, float3 V, LightSample light);

    // 4. Indirect / environment lighting (PBR IBL+SH9 or stylized ambient/matcap)
    static float3 evaluate_indirect(Surface surf, Params params, float3 V, IBLContext ibl);

    // 5. Importance sampling for PathTracer (PBR GGX/diffuse or custom stylized lobe)
    static BSDFSample sample_bsdf(Surface surf, Params params, float3 V, inout uint rng_state);
};

// Reusable PBR surface payload for built-in and custom PBR shading models
public struct PBRSurface : IMaterialSurface
{
    public float4 base_color;
    public float3 normal;
    public float3 emissive;
    public float  metallic;
    public float  roughness;
    public float  occlusion;
    public float  alpha_cutoff;
    public float  clear_coat;
    public float  clear_coat_roughness;

    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return base_color.a; }
    public float  get_alpha_cutoff() { return alpha_cutoff; }
    public float3 get_emissive()     { return emissive; }
    public float3 get_albedo_hint()  { return base_color.rgb; }
};

public float3 evaluate_pbr_direct(PBRSurface surf, float3 V, LightSample light)
{
    PBRMaterial mat;
    mat.base_color           = surf.base_color.rgb;
    mat.metallic             = surf.metallic;
    mat.roughness            = max(surf.roughness, 0.04);
    mat.reflectance          = 0.5;
    mat.clear_coat.factor    = surf.clear_coat;
    mat.clear_coat.roughness = max(surf.clear_coat_roughness, 0.04);
    mat.clear_coat.tint      = float3(0.0);
    mat.clear_coat.thickness = 0.0;

    return mat.evaluate(V, light.direction, surf.normal) * light.radiance * light.shadow;
}

public float3 evaluate_pbr_indirect(PBRSurface surf, float3 V, IBLContext ibl)
{
    float3 N   = surf.normal;
    float3 R   = reflect(-V, N);
    float  NoV = clamp(dot(N, V), 1e-4, 1.0);

    float  lod               = surf.roughness * 5.0;
    float3 prefiltered_color = ibl.environment_map.SampleLevel(ibl.sampler, R, lod).rgb;
    float2 env_brdf          = ibl.brdf_lut.SampleLevel(ibl.sampler, float2(NoV, surf.roughness), 0.0).rg;

    float3 F0           = lerp(float3(0.04), surf.base_color.rgb, surf.metallic);
    float3 F_env        = F0 + (max(float3(1.0 - surf.roughness), F0) - F0) * pow(1.0 - NoV, 5.0);
    float3 specular_ibl = prefiltered_color * (F_env * env_brdf.x + env_brdf.y);

    float3 diffuse_irradiance = evaluate_sh_irradiance(ibl.env_sh, N);

    float3 ambient;
    if (dot(diffuse_irradiance, diffuse_irradiance) < 1e-6) {
        ambient = surf.base_color.rgb * max(ibl.sun_intensity * 0.15, 0.04);
    } else {
        float3 kD = (1.0 - F_env) * (1.0 - surf.metallic);
        ambient   = kD * surf.base_color.rgb * diffuse_irradiance + specular_ibl;
    }

    return ambient * surf.occlusion + surf.emissive;
}

public BSDFSample sample_pbr_bsdf(PBRSurface surf, float3 V, inout uint rng_state)
{
    // Cosine-weighted hemisphere diffuse fallback sample
    rng_state = rng_state * 747796405u + 2891336453u;
    uint   w1 = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
    float  u1 = float((w1 >> 22u) ^ w1) / 4294967296.0;
    rng_state = rng_state * 747796405u + 2891336453u;
    uint   w2 = ((rng_state >> ((rng_state >> 28u) + 4u)) ^ rng_state) * 277803737u;
    float  u2 = float((w2 >> 22u) ^ w2) / 4294967296.0;

    float3 N  = surf.normal;
    float3 up = abs(N.z) < 0.999 ? float3(0.0, 0.0, 1.0) : float3(1.0, 0.0, 0.0);
    float3 T  = normalize(cross(up, N));
    float3 B  = cross(N, T);

    float phi       = 6.28318530718 * u1;
    float r         = sqrt(u2);
    float x         = r * cos(phi);
    float y         = r * sin(phi);
    float z         = sqrt(max(0.0, 1.0 - u2));
    float3 L        = normalize(T * x + B * y + N * z);
    float  cosTheta = max(dot(N, L), 1e-4);

    BSDFSample s;
    s.direction = L;
    s.pdf       = cosTheta / 3.14159265359;
    s.weight    = surf.base_color.rgb;
    s.is_delta  = false;
    return s;
}
