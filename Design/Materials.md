# Materials & Shading Models

Lyra's material system separates **shading model definitions** (`.matshader` + Slang `IMaterialShader` modules) from **material instances** (`MaterialAsset`, serialized as USDA `.material`) and **GPU bindless texture management** (`MaterialTextureTable`). This allows renderers (`Forward`, `Deferred`, `PathTracer`) and features (`GPUDrivenFeature`) to support both built-in and user-authored shading models uniformly.

---

## 1. Data-Driven Shading Models (`ShadingModelRegistry`)

Shading models are declared as USDA `.matshader` assets (e.g., `Engine/Assets/Shading/Standard.matshader`, `Unlit.matshader`, `Clearcoat.matshader`, `Subsurface.matshader`, `Toon.matshader`) and registered in `ShadingModelRegistry` (`Lyra/Rendering/ShadingModelRegistry.h`).

Each `ShadingModelInfo` records:
- **`id` (`ShadingModelID` / `GUID`)**: Deterministic identifier derived from a namespaced `shader_id` (e.g., `"lyra:Standard"`, `"game:RimGlow"`) via `ShadingModelRegistry::id_from_shader_id()`.
- **`slot` (`ushort`)**: Compact runtime table slot index.
- **`shader_module_path` & `struct_name`**: VFS path to the Slang module and the `IMaterialShader` struct name.
- **`params_size` & `params`**: Reflected byte size (16-byte aligned) and `ShaderParamField` metadata for the shader's `Params` struct.

---

## 2. Specialization & Reflection (`MaterialShaderCompiler`)

`MaterialShaderCompiler` (`Lyra/Rendering/MaterialShaderCompiler.h`) bridges `.matshader` archetypes, Slang compilation, and GPU parameter buffers:

```mermaid
flowchart LR
    MatShader[".matshader Asset"] --> Registry["ShadingModelRegistry"]
    Registry -->|"ShadingModelInfo"| Compiler["MaterialShaderCompiler"]
    Compiler -->|"generate_pass_shim() + specialize_pass()"| Shader["Specialized Pass ShaderModule"]
    Compiler -->|"reflect_params_layout()"| Layout["ShaderStructLayout (ShaderParamField)"]
    MatAsset["MaterialAsset Overrides"] --> Pack["pack_params()"]
    Layout --> Pack
    TexTable["MaterialTextureTable (Set 2)"] --> Pack
    Pack --> GPUBuf["16-byte Aligned GPU Buffer + MaterialParams"]
```

1. **Module Resolution**: Converts VFS paths (e.g., `sys://Shaders/Shading/Clearcoat.slang`) into Slang import module names (`Shading.Clearcoat`).
2. **Pass Specialization**: `generate_pass_shim()` and `specialize_pass()` generate and compile a Slang shim binding a `MaterialPassKind` template to the target `IMaterialShader` type.
3. **Layout Reflection**: `reflect_params_layout()` inspects the `TMat::Params` struct via `ShaderAPI` reflection, storing field offsets in `ShadingModelRegistry::set_params_layout()`.
4. **Reflection-Driven Packing**: `pack_params()` packs `MaterialAsset` parameter and texture overrides into a 16-byte aligned `Vector<uint8_t>` buffer purely from reflected `ShaderParamField` offsets.

---

## 3. Unified `MaterialParams`

For standard fast-path draw submission, `MaterialParams` (`Lyra/Rendering/MaterialParams.h`) provides an 80-byte, 16-byte aligned struct matching `sys://Shaders/Common/Material.slang`:

```cpp
struct alignas(16) MaterialParams
{
    Vector4       base_color           = Vector4(1.0f);
    float         metallic             = 0.0f;
    float         roughness            = 0.5f;
    float         clear_coat           = 0.0f;
    float         clear_coat_roughness = 0.04f;
    Vector4       emissive             = Vector4(0.0f);
    Vector4       custom_data          = Vector4(0.0f);
    uint          shading_model_id     = 0;
    float         alpha_cutoff         = 0.5f;
    MaterialFlags flags                = {};
    uint          custom_params_offset = 0;
};
```

- **`MaterialFlag`**: `DOUBLE_SIDED`, `ALPHA_TEST`, `UNLIT`, `HAS_NORMAL_MAP`, `HAS_EMISSIVE_MAP`, `TRANSMISSIVE`.
- **`custom_params_offset`**: Byte/element offset into the global custom material buffer for extended `IMaterialShader::Params` payloads.

---

## 4. Bindless Texture Table (`MaterialTextureTable`)

`MaterialTextureTable` (`Lyra/Rendering/MaterialTextureTable.h`) manages an engine-wide bindless texture and sampler table bound at **Set 2** across all renderers:

- Backed by an RHI `GPUResourceTable` (`samplers` at binding 0, `textures` at binding 1).
- Pre-populates fallback textures from `SystemResources`:
  - `SLOT_WHITE` (0), `SLOT_FLAT_NORMAL` (1), `SLOT_BLACK` (2).
- Pre-populates default samplers:
  - `SAMPLER_LINEAR_REPEAT` (0), `SAMPLER_LINEAR_CLAMP` (1), `SAMPLER_NEAREST_REPEAT` (2), `SAMPLER_NEAREST_CLAMP` (3).
- Uses `ResourceRetire` via `tick()` for deferred bindless slot reclamation after in-flight GPU frames complete.
- Shaders reference textures through `MaterialTextureHandle` (`{ uint index; uint sampler; }`), matching Slang's `TextureHandle` in `Common/MaterialShader.slang`.

---

## 5. Step-by-Step Tutorial: Authoring a Custom Shading Model

This walkthrough adds a project-defined Fresnel rim shading model (`game:RimGlow`) and creates a material instance using it.

### Step 1: Write the Slang `IMaterialShader` Module (`Assets/Shaders/Shading/RimGlow.slang`)
Define a `Params` struct (reflected automatically by `MaterialShaderCompiler`), a `Surface : IMaterialSurface`, and a `struct : IMaterialShader`:

```hlsl
module RimGlow;

import lyra;
import Common.MaterialShader;
import Common.SphericalHarmonics;

public struct RimGlowParams
{
    public float4 base_color;
    public float4 rim_color;

    [[lyra::range(0.5, 16.0)]] public float rim_power;
    [[lyra::range(0.0, 4.0)]]  public float rim_intensity;
    [[lyra::range(0.0, 1.0)]]  public float alpha_cutoff;
    public float _pad;

    public TextureHandle base_color_tex;
};

public struct RimGlowSurface : IMaterialSurface
{
    public float4 base_color;
    public float3 rim_color;
    public float3 normal;
    public float  rim_power;
    public float  rim_intensity;
    public float  alpha_cutoff;

    public float3 get_world_normal() { return normal; }
    public float  get_opacity()      { return base_color.a; }
    public float  get_alpha_cutoff() { return alpha_cutoff; }
    public float3 get_emissive()     { return float3(0.0); }
    public float3 get_albedo_hint()  { return base_color.rgb; }
};

public struct RimGlowMaterial : IMaterialShader
{
    public typedef RimGlowParams  Params;
    public typedef RimGlowSurface Surface;

    public static void deform_vertex(inout VertexAttributes v, GeometryContext ctx, RimGlowParams params) {}

    public static RimGlowSurface evaluate_surface(SurfaceInput input, RimGlowParams params)
    {
        float4 tex = sample_material_tex2d(params.base_color_tex, input, float4(1.0));

        RimGlowSurface surf;
        surf.base_color    = params.base_color * tex;
        surf.rim_color     = params.rim_color.rgb;
        surf.normal        = normalize(input.normal);
        surf.rim_power     = params.rim_power;
        surf.rim_intensity = params.rim_intensity;
        surf.alpha_cutoff  = params.alpha_cutoff;
        return surf;
    }

    public static float3 evaluate_direct(RimGlowSurface surf, RimGlowParams params, float3 V, LightSample light)
    {
        float3 N     = surf.normal;
        float3 L     = normalize(light.direction);
        float  ndotl = saturate(dot(N, L)) * light.shadow;
        float  rim   = pow(1.0 - saturate(dot(N, V)), max(surf.rim_power, 0.1)) * surf.rim_intensity;
        return (surf.base_color.rgb * ndotl + surf.rim_color * rim) * light.radiance;
    }

    public static float3 evaluate_indirect(RimGlowSurface surf, RimGlowParams params, float3 V, IBLContext ibl)
    {
        float3 irr = evaluate_sh_irradiance(ibl.env_sh, surf.normal);
        return surf.base_color.rgb * irr;
    }

    public static BSDFSample sample_bsdf(RimGlowSurface surf, RimGlowParams params, float3 V, inout uint rng_state)
    {
        // Lambertian cosine hemisphere sample
        BSDFSample s;
        s.direction = surf.normal;
        s.pdf       = 1.0 / 3.14159265359;
        s.weight    = surf.base_color.rgb;
        s.is_delta  = false;
        return s;
    }
};
```

### Step 2: Declare the `.matshader` Archetype (`Assets/Shading/RimGlow.matshader`)
Use a namespaced `info:id` (`<namespace>:<Name>`) and point `lyra:shaderModule` to the VFS path of your Slang module:

```usda
#usda 1.0
(
    defaultPrim = "RimGlow"
)

def MaterialShader "RimGlow"
{
    uniform token  info:id           = "game:RimGlow"
    uniform string lyra:shaderModule = "app://Shaders/Shading/RimGlow.slang"
    uniform string lyra:shaderType   = "RimGlowMaterial"
    uniform string lyra:domain       = "surface"
    uniform string lyra:blendMode    = "opaque"
    uniform string lyra:cullMode     = "back"
    uniform bool   lyra:depthWrite   = true
    uniform bool   lyra:depthTest    = true
}
```

Register your project's shading directory at startup (or let AMS load the `.matshader` asset):
```cpp
ShadingModelRegistry::register_directory(project.get_assets_root() / "Shading");
```

### Step 3: Create a Material Instance (`Assets/Materials/Shield.material`)
Reference `game:RimGlow` via `info:id` in a USDA `.material` file (or construct and save a `MaterialAsset` via `AssetServer::save_asset()`):

```usda
#usda 1.0
(
    defaultPrim = "Material"
)

def Material "Material"
{
    token outputs:surface.connect = </Material/SurfaceShader.outputs:surface>
    custom string lyra:blendMode = "opaque"
    custom string lyra:cullMode = "back"
    custom bool lyra:depthWrite = true
    custom bool lyra:depthTest = true

    def Shader "SurfaceShader"
    {
        uniform token info:id = "game:RimGlow"
        color3f inputs:diffuseColor = (0.15, 0.35, 0.8)
        float inputs:opacity = 1.0
        custom float4 inputs:rim_color = (0.4, 0.9, 1.0, 1.0)
        custom float inputs:rim_power = 3.0
        custom float inputs:rim_intensity = 1.5
        token outputs:surface
    }
}
```
