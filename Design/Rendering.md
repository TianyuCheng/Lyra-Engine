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

Rather than hardcoding a single monolithic pipeline, Lyra separates rendering into four distinct architectural layers:

| Layer | Responsibility | Key Types / Location |
| :--- | :--- | :--- |
| **Renderer** | Overall rendering strategy (`Forward`, `Deferred`, `GPUDriven`, `PathTracer`), plugin lifecycle, and hardware capability reporting | `RendererAPI`, `RendererManager`, `RendererCapabilities` |
| **Render Feature** | Independent, composable capabilities (Shadows, GI, SSAO, Bloom, TAA) bound to `RenderEvent` hook points | `RenderFeature`, `RenderFeatureSet`, `Modules/Features/` |
| **Render Pass** | Concrete GPU work (draw, compute, or ray tracing pass implementations) composed by features | `Lyra/Rendering/Passes/` |
| **FrameGraph** | Per-frame pass & transient resource dependency graph, automatic barriers, and command recording | `FrameGraph`, `FrameGraphBuilder` |

### `RendererManager` & `RendererAPI`
- **`RendererManager`** (`Lyra/Rendering/RendererManager.h`) manages the lifecycle and GPU-synchronized hot-swapping (`switch_renderer()`) of renderer plugins implementing `RendererAPI`.
- **Capabilities (`RendererCapabilityFlag` / `RendererCapabilityFlags`)**: Renderers report supported strategy/hardware capabilities (e.g., `RASTERIZATION`, `COMPUTE_CULLING`, `MESH_SHADERS`, `HARDWARE_RAYTRACING`) and `PrimitiveSupports` via `RendererCapabilities`, distinct from composable `RenderFeature` modules.
- **Available Renderers** (`Modules/Renderers/`):
  - `Forward`
  - `Deferred`
  - `GPUDriven`
  - `PathTracer`

### `RenderFeature`, `RenderEvent` & Dependency Model
- **`RenderFeature`** (`Lyra/Rendering/RenderFeature.h`) encapsulates one or more `RenderPass`es, binds callbacks to `RenderEvent` hook points on a `RenderFeatureSet`, and owns its configuration and inspector UI.
- **Available Feature Modules** (`Modules/Features/`): `Core`, `Environment`, `GI`, `GPUDriven`, `PathTracer`, `PostProcess`, `Scene`.

#### Feature Extension Contract
Each `RenderFeature` declares its dependencies and requirements so `RenderFeatureSet` can validate and order features automatically:
- **Feature Dependencies**:
  - `required_features`: Hard dependencies that must be registered, capability-compatible, and enabled (`dep -> feature`).
  - `optional_features`: Soft dependencies; if present and enabled, `dep` runs before `feature`.
- **Resource Contracts**:
  - `produced_resources`: Logical `frame_data` channel tokens published by the feature (e.g., `"scene_color"`, `"scene_depth"`, `"shadow_targets"`, `"motion_vectors"`).
  - `required_resources` / `optional_resources`: Logical channels consumed by the feature, creating implicit `producer -> consumer` edges.
- **Capability Requirements**:
  - `required_capabilities` (`RendererCapabilityFlags` / `PrimitiveSupports`) checked against the active renderer and negotiated GPU device features.

#### Topology & Resolution (`RenderFeatureSet::resolve()`)
- **`RenderEvent`** (`FRAME_PRE` → `SHADOW` → `DEPTH_PREPASS` → `BACKGROUND` → `OPAQUE` → `OPAQUE_POST` → `TRANSPARENT` → `UPSCALE` → `POST_PROCESS` → `TONEMAP` → `OVERLAY` → `FRAME_POST`) defines the macro phase ordering.
- Within and across phases, `RenderFeatureSet::resolve()` constructs a **DAG** from `required_features`, `optional_features`, and `produced_resources -> required_resources` edges (using `priority(RenderEvent)` and registration order as deterministic tie-breakers).
- Cycles, missing required features, missing resource producers, and unsupported capabilities are rejected during resolution with explicit diagnostics rather than failing silently mid-frame.

#### Configuration & Runtime Lifecycle
- **TOML Configuration & Introspection**: Features implement `configure(const TOML&)` (validated mutation) and `serialize() -> TOML`, plus raw C++ ImGui `inspect()`. An optional `describe() -> TOML` returns per-key metadata (description, `min`/`max`, options) so external tools and Agent APIs can discover and validate parameters without a separate schema DSL.
- **Safe Runtime Toggling**: Disabling a feature required by another enabled feature is rejected by default (unless `cascade = true` is explicitly requested).
- **Resource Residency**: Disabling a feature skips its `RenderEvent` hooks while keeping GPU resources warm for hitch-free editor toggling; explicit `trim_inactive()` or `shutdown()` releases resources safely through `ResourceRetire`.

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
- **`FrameScheduler`** owns the GPU `FrameArena`, `FrameGraphAllocator` and `ResourceRetire` for a device. The allocator owns the queue timeline. Renderer plugins can change without resetting these shared resources.
- **`FrameArena`** stores transient GPU bind groups and mapped uniform pages. Feature CPU scratch allocations use the separate `MemoryArena` in `RenderFrameContext`.

### GPU frame lifecycle

`RenderLayer` registers `FrameScheduler*` as a service. It calls `begin_frame()` at `RENDER_PRE`, after the RHI slot wait and before skinning. The scheduler waits for the previous uses of the incoming slot on all queues, advances deferred deletion, polls completed checkpoints, ages unused allocations and resets the slot. Slot count follows the configured frames in flight.

Each host can compose zero or more graphs per frame. Call `scheduler.execute(builder, command)` for each graph and submit the caller's command before frame end. For independent work that uses the arena, such as skinning, use `scheduler.submit(command, queue)` to record a checkpoint and submit together. The graph already signals its own checkpoints.

At `RENDER_POST`, `end_frame()` saves the last submitted value on each queue, including frames without a drawable. A standalone host can initialize the scheduler with a device and slot count and call the same pair once per logical frame without a renderer plugin or swapchain. Shut it down before destroying the device.

---

## 4. Material & Shading Architecture

Material parameters and shading models are data-driven and unified across all renderers. See [Materials & Shading Models](Materials.md) for the full design.

- **`MaterialParams`** (`Lyra/Rendering/MaterialParams.h`): 80-byte, 16-byte-aligned struct matching `sys://Shaders/Common/Material.slang`, carrying `base_color`, `metallic`, `roughness`, `clear_coat`, `clear_coat_roughness`, `emissive`, `custom_data`, `shading_model_id`, `alpha_cutoff`, `MaterialFlags`, and `custom_params_offset`.
- **`ShadingModelRegistry` & `.matshader`**: Registers built-in and custom `IMaterialShader` archetypes (`Standard`, `Unlit`, `Clearcoat`, `Subsurface`, `Toon`) from `Engine/Assets/Shading/`.
- **`MaterialShaderCompiler`**: Specializes render pass templates against any `IMaterialShader` and packs reflected `MaterialAsset` overrides into 16-byte aligned GPU buffers.
- **`MaterialTextureTable`**: Engine-wide bindless texture and sampler table (Set 2) backed by `GPUResourceTable`.
- **`CustomPipelineID`**: Strongly typed pipeline handle (`CustomPipelineID::standard()` or custom IDs) used by `MeshPass` to bucket and sort draw calls, minimizing pipeline state switches.
