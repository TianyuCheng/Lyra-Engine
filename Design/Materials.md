# Materials & Shading Models

Lyra's material system separates **shading model definitions** (`.matshader` + Slang `IMaterialShader` modules) from **material instances** (`MaterialAsset`) and **GPU bindless texture management** (`MaterialTextureTable`). This allows renderers (`Forward`, `Deferred`, `GPUDriven`, `PathTracer`) to support both built-in and user-authored shading models uniformly.

---

## 1. Data-Driven Shading Models (`ShadingModelRegistry`)

Shading models are declared as `.matshader` assets (e.g., `Engine/Assets/Shading/Standard.matshader`, `Unlit.matshader`, `Clearcoat.matshader`, `Subsurface.matshader`, `Toon.matshader`) and registered in `ShadingModelRegistry` (`Lyra/Rendering/ShadingModelRegistry.h`).

Each `ShadingModelInfo` records:
- **`id` (`ShadingModelID` / `GUID`)**: Deterministic identifier derived from a namespaced `shader_id` (e.g., `"lyra:Standard"`, `"game:Toon"`) via `ShadingModelRegistry::id_from_shader_id()`.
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
