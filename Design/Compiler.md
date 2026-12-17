# Shader Compiler & Cache

The **Compiler Subsystem** (`Lyra/Compiler/`) abstracts shader compilation, cross-target lowering, reflection, and persistent disk caching.

---

## 1. Plugin Interface (`ShaderAPI`)

`ShaderAPI` (`Lyra/Compiler/SLCAPI.h`) exposes a modular compiler interface implemented by `Modules/Compiler/Slang`:

- **Compiler & Modules**: `create_compiler()`, `delete_compiler()`, `create_module()`, `delete_module()`.
- **Reflection**: `create_reflection()`, `delete_reflection()`.
- **Outputs & Layout Queries**:
  - `get_shader_blob()`: Retrieves compiled bytecode (SPIR-V, DXIL, or MSL depending on `CompileTarget`).
  - `get_vertex_attributes()`: Reflects vertex input attributes (`GPUVertexAttribute`).
  - `get_bind_group_layouts()` & `get_bind_group_location()`: Reflects `GPUBindGroupLayoutDescriptor` tables and `[[lyra::group(N)]]` / `[[lyra::binding(...)]]` annotations.
  - `get_immediate_size()`: Reflects push/root constant size for `[[lyra::immediates]]`.
  - `get_struct_layout()`: Reflects arbitrary Slang struct fields (`ShaderParamFieldDesc`) for data-driven material parameter packing.

---

## 2. Content-Addressable `ShaderCache`

`ShaderCache` (`Lyra/Compiler/ShaderCache.h`) persists compiled `ShaderAsset` binaries outside the source tree (`<cache_dir>/<target>/<hash>.shader`):

```mermaid
flowchart LR
    Req["Shader Request (VFS Path, Defines, Target)"] --> Key["ShaderCache::compute_key()"]
    Key --> Lookup{"ShaderCache::lookup()"}
    Lookup -->|"Cache Hit"| Asset["Cached ShaderAsset"]
    Lookup -->|"Cache Miss"| Slang["ShaderAPI (Modules/Compiler/Slang)"]
    Slang --> Store["ShaderCache::store() (Atomic Write)"]
    Store --> Asset
```

- **Deterministic Keys**: `compute_key()` hashes the shader source, transitive `#include` / `import` dependencies resolved through `FileLoader`, preprocessor `ShaderDefine` values, `CompileTarget`, and entry points into a 128-bit hex key.
- **Target Isolation**: `target_subdir()` separates cached artifacts by `CompileTarget` (SPIR-V, DXIL, MSL).
- **Atomic Storage & Read-Only Mode**: `store()` writes compiled `ShaderAsset` blobs atomically; `ShaderCacheDescriptor::read_only` supports shipping pre-warmed caches without runtime writes.
