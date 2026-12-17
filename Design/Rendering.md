# Rendering Architecture

The **Rendering Subsystem** (`Lyra/Rendering/`) bridges the scene representation (`Lyra/Scene/`, `Lyra/Components/`), the asset management system (`Lyra/Assets/`), and the low-level Render Hardware Interface (`Lyra/Graphics/`).

It is responsible for multi-view scene extraction, composable culling, modular renderer & feature execution, data-driven material/shading compilation, GPU memory/timeline management, and driving multi-pass execution through the Frame Graph.

---

## 1. Scene Extraction & Multi-View Architecture

Rendering in Lyra operates on a decoupled extraction model to isolate render pass recording from ECS hierarchy mutation and gameplay simulation.

```mermaid
flowchart TD
    ECS["ECS World (SceneTree / Registry)"] -->|"extract_scene()"| RS["RenderScene (Lights, Meshes, Meshlets, Splats, SDF, BVH)"]
    ECS -->|"extract_view()"| RV["RenderViewRegistry (RenderViews & PerViewResourceMap)"]
    RS --> Cull["CullQuery (SceneCull)"]
    RV --> Cull
    Cull --> Renderer["RendererAPI & RenderFeatureSet (RenderEvent Hooks)"]
    Renderer --> FG["FrameGraph Passes & GPU Command Recording"]
```

### Multi-View Extraction (`RenderWorld`)
- **`extract_scene()`**: Runs once per frame to extract shared scene-level data (lights, meshes, skeletal skinning, acceleration structures) into `RenderScene`.
- **`extract_view()` / `extract_primary_view()`**: Extracts individual camera views into registered `RenderViewID` slots managed by `RenderViewRegistry`, enabling editor viewports, picture-in-picture, and shadow/reflection views to share a single `RenderScene`.
- **`PerViewResourceMap`**: Associates persistent per-view GPU history (e.g., TAA history, exposure adaptation, motion vectors) with each `RenderViewID`.
- **Composable Culling (`SceneCull.h`)**: Passes query visible primitives via a composable `CullQuery` API rather than ad-hoc array scans.

---

## 2. Modular Renderers & Render Features

Rather than hardcoding a single monolithic pipeline, Lyra separates **Renderers** (high-level frame orchestrators) from **RenderFeatures** (composable rendering capabilities):

### `RendererManager` & `RendererAPI`
- **`RendererManager`** (`Lyra/Rendering/RendererManager.h`) manages the lifecycle and runtime hot-swapping (`switch_renderer()`) of renderer plugins implementing `RendererAPI`.
- **Available Renderers** (`Modules/Renderers/`):
  - `Forward`
  - `Deferred`
  - `GPUDriven`
  - `PathTracer`

### `RenderFeature` & `RenderEvent`
- **`RenderFeature`** (`Lyra/Rendering/RenderFeature.h`) encapsulates one or more low-level passes, its own TOML configuration (`configure()` / `serialize()`), and ImGui inspector controls (`inspect()`).
- Features bind callbacks to `RenderEvent` hook points on a `RenderFeatureSet` with explicit execution priorities.
- **Available Feature Modules** (`Modules/Features/`): `Core`, `Environment`, `GI`, `GPUDriven`, `PathTracer`, `PostProcess`, `Scene`.

---

## 3. Geometric Primitives & GPU Memory

Lyra supports multiple geometric presentation paths adapted to different rendering algorithms and hardware tiers:

| Primitive Category | Representation | Target Pipeline |
| :--- | :--- | :--- |
| `MeshPrimitive` | Traditional indexed triangle buffers (`IndexedGeometry`, `MeshLOD`) | Rasterizer (Forward, Deferred GBuffer, Shadow Passes) |
| `MeshletPrimitive` | Cluster meshlet batches (`MeshletGeometry`) | Task / Mesh shader pipelines (GPUDriven) |
| `GaussianSplat` | 3D Gaussian Splatting primitives (`Lyra/Rendering/GaussianSplat.h`) | Compute sort & splat rasterization passes |
| `SDFPrimitive` | Analytic shapes (Sphere, Box, Capsule) & CSG operations | Raymarching compute passes |
| `BVHPrimitive` | Bottom-Level Acceleration Structure (`GPUBlasHandle`) | Hardware ray tracing pipelines (`GPUTlas`) |

### Geometry & Lifetime Infrastructure
- **`GeometryCache` & `GeometryBufferPool`**: Manage GPU vertex/index/meshlet buffer residency and sub-allocation.
- **`GeometryBindGroupCache`**: Caches bind groups for geometry buffers across passes.
- **`SystemTextures`, `SystemSamplers`, `SystemResources`**: Centralized engine-wide fallback textures (white, flat normal, black) and standard samplers.
- **`GPUTimeline` & `ResourceRetire`**: Track monotonic fence checkpoints across `GRAPHICS`, `COMPUTE`, and `TRANSFER` queues so transient and deleted GPU resources are safely reclaimed only after GPU completion.
- **`FrameArena`**: Per-frame linear CPU allocator passed via `RenderFrameContext` for zero-churn transient pass data.

---

## 4. Material & Shading Architecture

Material parameters and shading models are data-driven and unified across all renderers. See [Materials & Shading Models](Materials.md) for the full design.

- **`MaterialParams`** (`Lyra/Rendering/MaterialParams.h`): 80-byte, 16-byte-aligned struct matching `sys://Shaders/Common/Material.slang`, carrying `base_color`, `metallic`, `roughness`, `clear_coat`, `clear_coat_roughness`, `emissive`, `custom_data`, `shading_model_id`, `alpha_cutoff`, `MaterialFlags`, and `custom_params_offset`.
- **`ShadingModelRegistry` & `.matshader`**: Registers built-in and custom `IMaterialShader` archetypes (`Standard`, `Unlit`, `Clearcoat`, `Subsurface`, `Toon`) from `Engine/Assets/Shading/`.
- **`MaterialShaderCompiler`**: Specializes render pass templates against any `IMaterialShader` and packs reflected `MaterialAsset` overrides into 16-byte aligned GPU buffers.
- **`MaterialTextureTable`**: Engine-wide bindless texture and sampler table (Set 2) backed by `GPUResourceTable`.
- **`CustomPipelineID`**: Strongly typed pipeline handle (`CustomPipelineID::standard()` or custom IDs) used by `MeshPass` to bucket and sort draw calls, minimizing pipeline state switches.
