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
| **Renderer** | Overall rendering strategy (`Forward`, `Deferred`, `PathTracer`), plugin lifecycle, and hardware capability reporting | `RendererAPI`, `RendererManager`, `RendererCapabilities` |
| **Render Feature** | Independent, composable capabilities (Shadows, GI, GPUDriven, Bloom, TAA, Vignette) bound to `RenderEvent` hook points | `RenderFeature`, `RenderFeatureSet`, `Modules/Features/` |
| **Render Pass** | Concrete GPU work (draw, compute, or ray tracing pass implementations) composed by features | `Lyra/Rendering/Passes/` |
| **FrameGraph** | Per-frame pass & transient resource dependency graph, automatic barriers, and command recording | `FrameGraph`, `FrameGraphBuilder` |

### `RendererManager` & `RendererAPI`
- **`RendererManager`** (`Lyra/Rendering/RendererManager.h`) manages the lifecycle and GPU-synchronized hot-swapping (`switch_renderer()`) of renderer plugins implementing `RendererAPI`.
- **Capabilities (`RendererCapabilityFlag` / `RendererCapabilityFlags`)**: Renderers report supported strategy/hardware capabilities (e.g., `RASTERIZATION`, `COMPUTE_CULLING`, `MESH_SHADERS`, `HARDWARE_RAYTRACING`) and `PrimitiveSupports` via `RendererCapabilities`, constrained against actual hardware features via `resolve_renderer_capabilities()`.
- **Available Renderers** (`Modules/Renderers/`):
  - `Forward` (`lyra-forward`)
  - `Deferred` (`lyra-deferred`)
  - `PathTracer` (`lyra-pathtracer`)

### `RenderFeature`, `RenderEvent` & Dependency Model
- **`RenderFeature`** (`Lyra/Rendering/RenderFeature.h`) encapsulates one or more `RenderPass`es, binds callbacks to `RenderEvent` hook points on a `RenderFeatureSet`, and owns its configuration and inspector UI.
- **Available Feature Modules** (`Modules/Features/`): `Core` (`ForwardFeature`, `DeferredFeature`), `Environment` (`CloudFeature`, `FogFeature`, `OceanFeature`), `GI` (`DDGIFeature`, `SSGIFeature`, `SurfelGIFeature`, `VoxelGIFeature`), `GPUDriven` (`GPUDrivenFeature`), `PathTracer` (`PathTracerFeature`), `PostProcess` (`AutoExposureFeature`, `BloomFeature`, `DepthOfFieldFeature`, `FXAAFeature`, `TAAFeature`, `VignetteFeature`), `Scene` (`EditorGridFeature`, `GaussianSplatFeature`).

#### Feature Dependency & Capability Contract
Each `RenderFeature` declares its dependencies and hardware requirements so `RenderFeatureSet` can validate and order features automatically:
- **Feature Dependencies**:
  - `required_features()`: Hard dependencies that must be registered, capability-compatible, and enabled (`dep -> feature`).
  - `optional_features()`: Soft dependencies; if present and enabled, `dep` runs before `feature`.
- **Capability Requirements**:
  - `required_capabilities()` (`RendererCapabilityFlags`) and `required_primitives()` (`PrimitiveSupports`), checked against the active renderer and negotiated GPU device features.
- **Cross-Feature Data Sharing (`RenderFrameData`)**:
  - Features exchange FrameGraph handles and pass outputs via typed structs stored in `ctx.frame_data` (`SceneTargets`, `ShadowTargets`, `LightCullingTargets`, `BackgroundState` in `Lyra/Rendering/RenderEvent.h`).

#### Topology & Resolution (`RenderFeatureSet::resolve()`)
- **`RenderEvent`** (`FRAME_PRE` → `SHADOW` → `DEPTH_PREPASS` → `BACKGROUND` → `OPAQUE` → `OPAQUE_POST` → `TRANSPARENT` → `UPSCALE` → `POST_PROCESS` → `TONEMAP` → `OVERLAY` → `FRAME_POST`) defines the macro phase ordering.
- `RenderFeatureSet::resolve()` builds a topological order from `required_features()` and `optional_features()` dependencies (using `priority(RenderEvent)` and registration order as deterministic tie-breakers).
- Cycles, missing required features, and unsupported capabilities are rejected during resolution with explicit `Result<void>` diagnostics rather than failing silently mid-frame.

#### Configuration & Runtime Lifecycle
- **TOML Configuration & Introspection**: Features implement `configure(const TOML&)` (validated mutation) and `serialize() -> TOML` under `[features.<name>]`, plus `lyra::ui` widgets in `inspect()`. An optional `describe() -> TOML` returns per-key metadata (description, `min`/`max`, options) so external tools can discover and validate parameters without a separate schema DSL.
- **Safe Runtime Toggling**: `set_feature_enabled(name, enabled, cascade)` rejects disabling a feature required by another enabled feature unless `cascade = true` is explicitly passed.
- **Resource Residency**: Disabling a feature skips its `RenderEvent` hooks while keeping GPU resources warm for hitch-free editor toggling; explicit `trim_inactive()` or `shutdown()` releases resources safely through `ResourceRetire`.

---

## 3. Geometric Primitives & GPU Memory

Lyra supports multiple geometric presentation paths adapted to different rendering algorithms and hardware tiers:

| Primitive Category | Representation | Target Pipeline |
| :--- | :--- | :--- |
| `MeshPrimitive` | Traditional indexed triangle buffers (`IndexedGeometry`, `MeshLOD`) | Rasterizer (Forward, Deferred GBuffer, Shadow Passes) |
| `MeshletPrimitive` | Cluster meshlet batches (`MeshletGeometry`) | Task / Mesh shader pipelines (`GPUDrivenFeature`) |
| `GaussianSplat` | 3D Gaussian Splatting primitives (`Lyra/Rendering/GaussianSplat.h`) | Compute sort & splat rasterization passes (`GaussianSplatFeature`) |
| `SDFPrimitive` | Analytic shapes (Sphere, Box, Capsule) & CSG operations | Raymarching compute passes |
| `BVHPrimitive` | Bottom-Level Acceleration Structure (`GPUBlasHandle`) | Hardware ray tracing pipelines (`GPUTlas`, `PathTracer`) |

### Geometry & Lifetime Infrastructure
- **`GeometryCache` & `GeometryBufferPool`**: Manage GPU vertex/index/meshlet buffer residency and sub-allocation.
- **`GeometryBindGroupCache`**: Caches bind groups for geometry buffers across passes.
- **`SystemTextures`, `SystemSamplers`, `SystemResources`**: Centralized engine-wide fallback textures (white, flat normal, black) and standard samplers.
- **`FrameScheduler`** owns the GPU `FrameArena`, `FrameGraphAllocator`, and `ResourceRetire` for a device. The allocator owns the queue timeline. Renderer plugins can change without resetting these shared resources.
- **`FrameArena`** stores transient GPU bind groups and mapped uniform pages. Feature CPU scratch allocations use the separate `MemoryArena` in `RenderFrameContext`.

### GPU Frame Lifecycle

`RenderLayer` registers `FrameScheduler*` as a service. It calls `begin_frame()` at `RENDER_PRE`, after the RHI slot wait and before skinning. The scheduler waits for the previous uses of the incoming slot on all queues, advances deferred deletion, polls completed checkpoints, ages unused allocations, and resets the slot. Slot count follows the configured frames in flight.

Each host can compose zero or more graphs per frame. Call `scheduler.execute(builder, command)` for each graph and submit the caller's command before frame end. For independent work that uses the arena, such as skinning, use `scheduler.submit(command, queue)` to record a checkpoint and submit together. The graph already signals its own checkpoints.

At `RENDER_POST`, `end_frame()` saves the last submitted value on each queue, including frames without a drawable. A standalone host can initialize the scheduler with a device and slot count and call the same pair once per logical frame without a renderer plugin or swapchain. Shut it down before destroying the device.

---

## 4. Material & Shading Architecture

Material parameters and shading models are data-driven and unified across all renderers. See [Materials & Shading Models](Materials.md) for the full design and custom shading model tutorial.

- **`MaterialParams`** (`Lyra/Rendering/MaterialParams.h`): 80-byte, 16-byte-aligned struct matching `sys://Shaders/Common/Material.slang`, carrying `base_color`, `metallic`, `roughness`, `clear_coat`, `clear_coat_roughness`, `emissive`, `custom_data`, `shading_model_id`, `alpha_cutoff`, `MaterialFlags`, and `custom_params_offset`.
- **`ShadingModelRegistry` & `.matshader`**: Registers built-in and custom `IMaterialShader` archetypes (`Standard`, `Unlit`, `Clearcoat`, `Subsurface`, `Toon`) from `Engine/Assets/Shading/`.
- **`MaterialShaderCompiler`**: Specializes render pass templates against any `IMaterialShader` and packs reflected `MaterialAsset` overrides into 16-byte aligned GPU buffers.
- **`MaterialTextureTable`**: Engine-wide bindless texture and sampler table (Set 2) backed by `GPUResourceTable`.
- **`CustomPipelineID`**: Strongly typed pipeline handle (`CustomPipelineID::standard()` or custom IDs) used by `MeshPass` to bucket and sort draw calls, minimizing pipeline state switches.

---

## 5. Step-by-Step Tutorial: Implementing a Custom `RenderFeature`

Follow this pattern (modeled on `Modules/Features/PostProcess/VignetteFeature.cpp`) to add a new post-process or rendering feature that integrates with `RenderFeatureSet`, `RenderFrameData`, TOML presets, and the editor inspector.

### Step 1: Declare the Feature Subclass
Inherit from `RenderFeature`, declare a unique name, lifecycle overrides, and any feature/capability dependencies:

```cpp
#include <Lyra/Rendering.hpp>
#include <Lyra/UISystem.hpp>

using namespace lyra;

struct SepiaFeature : RenderFeature
{
    auto get_name() const -> StringView override { return "Sepia"; }

    void bind(RenderFeatureSet& features) override
    {
        features.bind<RenderEvent::POST_PROCESS, &SepiaFeature::execute>(*this);
    }

    bool init(const RenderInitContext& ctx) override
    {
        device = ctx.device;
        return device.valid();
    }

    void shutdown() override
    {
        // release pipelines or persistent textures here
    }

    void execute(const RenderFrameContext& ctx)
    {
        if (!enabled || strength <= 0.0f) return;

        auto* targets = ctx.frame_data ? ctx.frame_data->try_get<SceneTargets>() : nullptr;
        if (!targets || !targets->color.valid()) return;

        // Add a FrameGraph pass reading targets->color and writing a new HDR output:
        // auto out = sepia_pass.add(ctx.builder, targets->color, ctx.display_extent, strength);
        // targets->color = out.color_output;
    }

    void inspect() override
    {
        ui::properties([&]() {
            ui::number("Strength", strength, {.speed = 0.01f, .min = 0.0f, .max = 1.0f});
        });
    }

    bool configure(const TOML& config) override
    {
        if (auto v = config["enabled"].value<bool>()) enabled = *v;
        if (auto v = config["strength"].value<double>()) {
            strength = std::clamp(static_cast<float>(*v), 0.0f, 1.0f);
        }
        return true;
    }

    TOML serialize() const override
    {
        TOML tbl;
        tbl.insert_or_assign("enabled", enabled);
        tbl.insert_or_assign("strength", static_cast<double>(strength));
        return tbl;
    }

    GPUDevice device;
    float     strength = 0.35f;
};
```

### Step 2: Register, Resolve, and Configure the Feature
Register the feature on the renderer's `RenderFeatureSet` before calling `init()` (which resolves dependencies and initializes all features):

```cpp
RenderFeatureSet features;
features.add_feature<SepiaFeature>();

if (auto res = features.init(init_ctx); !res) {
    spdlog::error("Feature initialization failed: {}", res.error());
}

// Configure from TOML ([features.Sepia] section)
TOML config = toml::parse(R"(
[features.Sepia]
enabled = true
strength = 0.5
)");
(void)features.configure(config);
```

### Step 3: Toggle Safely at Runtime
```cpp
// Disables Sepia without destroying GPU pipelines immediately
if (auto res = features.set_feature_enabled("Sepia", false); !res) {
    spdlog::warn("Cannot disable Sepia: {}", res.error());
}

// Optionally reclaim inactive feature GPU allocations later
features.trim_inactive();
```
