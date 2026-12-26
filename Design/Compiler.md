# Shader Compiler & Cache

The **Compiler Subsystem** (`Lyra/Compiler/`) abstracts shader compilation, cross-target lowering, reflection, and persistent disk caching.

---

## 1. Plugin Interface (`ShaderAPI`)

`ShaderAPI` (`Lyra/Compiler/SLCAPI.h`) exposes a modular compiler interface implemented by `Modules/Compiler/Slang`:

- **Identity & Caching**: `get_api_name()`, `get_cache_tag()` (combines compiler build tag, built-in module digest, and preprocess version for cache invalidation).
- **Compiler & Modules**: `create_compiler()`, `delete_compiler()`, `create_module()`, `delete_module()`.
- **Reflection**: `create_reflection()`, `delete_reflection()`.
- **Outputs & Layout Queries**:
  - `get_shader_blob()`: Retrieves compiled bytecode (SPIR-V, DXIL, or MSL depending on `CompileTarget`).
  - `get_vertex_inputs()`: Reflects vertex input streams (`View<ShaderVertexInput>`), mapped to `GPUVertexAttribute` via `ShaderReflection::get_vertex_attributes()` or `resolve_vertex_attributes()`.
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

- **Deterministic Keys**: `compute_key()` hashes the shader source, transitive `#include` / `import` dependencies resolved through `FileLoader`, preprocessor `ShaderDefine` values, `CompileTarget`, `compiler_tag`, and entry points into a 128-bit hex key.
- **Target Isolation**: `target_subdir()` separates cached artifacts by `CompileTarget` (SPIR-V, DXIL, MSL).
- **Atomic Storage & Read-Only Mode**: `store()` writes compiled `ShaderAsset` blobs atomically; `ShaderCacheDescriptor::read_only` supports shipping pre-warmed caches without runtime writes.
- **One-Call Convenience**: `ShaderCache::compile(cache, compiler, loader, target, desc, entry_points)` checks the cache, compiles and reflects on miss, stores the result, and returns `Result<ShaderAsset>`.

---

## 3. Practical Example: Compiling & Reflecting a Slang Shader

```cpp
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

void compile_and_reflect(Compiler compiler, ShaderCache* cache, FileLoader* loader, CompileTarget target)
{
    CompileDescriptor desc{};
    desc.path = "sys://Shaders/Common/Fullscreen.slang";

    // Option A: Compile + reflect through ShaderCache (recommended at runtime)
    Array<StringView, 2> entries = {"vs_main", "fs_main"};
    if (auto asset = ShaderCache::compile(cache, compiler, loader, target, desc, entries)) {
        spdlog::info("Compiled shader with {} entry blob(s)", asset->entries.size());
    } else {
        spdlog::error("Shader compile failed: {}", asset.error());
    }

    // Option B: Direct Compiler + ShaderReflection queries
    auto mod = compiler.compile(desc);
    if (!mod) {
        spdlog::error("Compile failed: {}", mod.error());
        return;
    }

    auto refl = compiler.reflect({
        ShaderEntryPoint(*mod, "vs_main"),
        ShaderEntryPoint(*mod, "fs_main"),
    });
    if (!refl) {
        spdlog::error("Reflection failed: {}", refl.error());
        return;
    }

    auto layouts        = (*refl)->get_bind_group_layouts();
    auto immediate_size = (*refl)->get_immediate_size();
    if (layouts && immediate_size) {
        spdlog::info("Reflected {} bind group(s), {} immediate bytes", layouts->size(), *immediate_size);
    }
}
```
