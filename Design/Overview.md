# Overview

**Lyra-Engine** is my attempt to create a rendering-focused engine.

I have always been fond of creating a working rendering engine from scratch. In the past, I made multiple attempts, but none got very far due to a lack of time and experience. In those attempts, I mostly worked on Vulkan-based projects and implemented rendering techniques including PBR shading, deferred rendering, and surfel-based global illumination. While those projects were functional, they were scattered across separate repositories and tied exclusively to Vulkan. My goal with Lyra is to build a unified codebase that I can leverage across future graphics and rendering projects.

## Documentation

- [Projects & `lyra` CLI](Projects.md)
- [Graphics API Design](Graphics.md)
- [Rendering Architecture](Rendering.md)
- [Materials & Shading Models](Materials.md)
- [Asset Management System](Assets.md)
- [Job System](JobSystem.md)
- [Scripting System](Scripting.md)
- [Scene Architecture](Scene.md)
- [Virtual File System](FileSystem.md)
- [Shader Compiler](Compiler.md)
- [Physics System](Physics.md)
- [Audio System](Audio.md)
- [UI System & Editor](UISystem.md)
- [Windowing & Input](Platform.md)

## Architecture

The engine architecture is heavily inspired by [Our Machinery](https://ruby0x1.github.io/machinery_blog_archive/). Subsystems are compiled as shared libraries (or linked as builtins) and loaded through clean API interfaces. This approach forces clear API boundaries early on, making implementations interchangeable. For example, different graphics backends (Vulkan, D3D12, Metal) reside in separate modules and can be selected at runtime.

Unlike Our Machinery, I chose to use C++ rather than strictly sticking to a C ABI. A strict C ABI introduces substantial boilerplate that is unnecessary for a solo developer project where the engine and modules are built with the same compiler toolchain. While not strictly bound to the C ABI, modules still expose their interfaces through C-style structs of function pointers (`create`, `prepare`, `cleanup`). C++ helper classes wrap these raw interfaces to provide convenient, type-safe abstractions.

### Repository Layout

The codebase is organized into several key directories:

- **`Engine/`**: Core engine modules and public headers (`Lyra/`):
  - `Utilities`: Foundation types, memory allocators, math, strings, containers, `Result<T>`, spatial math, and plugin loaders.
  - `Graphics`: The Render Hardware Interface (RHI) definitions, diagnostics, and types.
  - `Rendering`: The Frame Graph execution system, modular `RendererAPI` / `RenderFeature`, `RenderWorld`, data-driven shading, and GPU memory/timeline managers.
  - `Assets`: The Asset Management System (AMS), registries, loaders, cookers, savers, and previewers.
  - `FileSystem`: Virtual File System (VFS) interfaces, package archives, and loaders.
  - `Compiler`: Shader compiler interfaces (Slang) and content-addressable `ShaderCache`.
  - `Windowing`: Window System Interface (WSI) definitions.
  - `InputSystem`: Input devices, action/axis mappings, filters, and state management.
  - `JobSystem`: Multithreaded task scheduling, C++20 coroutines, and heterogeneous CPU/GPU dispatch.
  - `Scene`: World hierarchy, `SceneTree`, `SceneManager`, `AnimationSystem`, and `OctTree`/`QuadTree`.
  - `Components`: ECS component definitions (`Transform`, `Camera`, `Light`, `Mesh`, `SkinnedMesh`, `Physics`, `Audio`, `Sun`, `Cloudscape`, `Water`, `SDFVolume`, `VolumeMedium`, `GaussianSplat`).
  - `Geometry`: Mesh processing and geometry utilities (`MeshProcessor`).
  - `Physics`: Physics Engine Interface (`PhysicsAPI`), rigid bodies, shapes, queries, and events.
  - `Audio`: Audio Engine Interface (`AudioAPI`), clips, bus mixing, and 3D playback.
  - `UISystem`: UI renderer abstractions (`GUIAPI`) and immediate-mode GUI widgets (`lyra::ui`).
  - `Runtime`: Application lifecycle manager, `Project` host, `AppAPI`, `AppContext` (`Services`), and layers.
- **`Modules/`**: Implementations loaded as plugins or modular libraries:
  - `Graphics/`: Vulkan, D3D12, Metal, `MockGPU`, and `SoftGPU` RHI backends.
  - `Renderers/`: Modular renderer implementations (`Forward`, `Deferred`, `PathTracer`).
  - `Features/`: Composable rendering features (`Core`, `Environment`, `GI`, `GPUDriven`, `PathTracer`, `PostProcess`, `Scene`).
  - `Windowing/`: GLFW and `Mock` windowing implementations.
  - `Compiler/`: Slang shader compilation and reflection backend.
  - `FileSystem/`: Native/PhysFS filesystem loaders and ZIP/PAK package writers.
  - `UISystem/`: Dear ImGui rendering backend (wrapped behind `lyra::ui`).
  - `Physics/`: Jolt Physics and `Mock` backends.
  - `Audio/`: Miniaudio and `Mock` backends.
  - `Scripting/`: Built-in script modules (e.g., `CameraControl`).
  - `Assets/`: Cookers and loaders for meshes, models, materials, textures, shaders, Gaussian splats, previews, and scenes.
  - `Toolkit/`: `AppAPI` application plugins (`Editor` and `Player`) and shared launch options.
- **`Samples/`**: Example user projects such as `Samples/HelloWorld`.
- **`Tools/`**: The `lyra` CLI (including in-process asset cooking and packaging), `lyra-bindgen` code generator, SDK CMake packaging configs, build/test scripts, and vendor find-modules.

### Plugin System

Each module defines a struct of function pointers and exports standard entry points: `create()`, `prepare()`, and `cleanup()`. Modules can be dynamically loaded at runtime using `Plugin<APIType>` or statically wired using `BuiltinPlugin<APIType>`.

For example, the windowing system defines `WindowAPI` (`Lyra/Windowing/WSIAPI.h`):

```cpp
struct WindowAPI
{
    auto (*get_api_name)() -> CString;

    void (*list_monitors)(uint& count, MonitorInfo* monitors);

    bool (*create_window)(const WindowDescriptor& desc, WindowHandle& window);
    void (*delete_window)(WindowHandle window);

    void (*set_window_pos)(WindowHandle window, int x, int y);
    void (*get_window_pos)(WindowHandle window, int& x, int& y);

    void (*set_window_size)(WindowHandle window, uint width, uint height);
    void (*get_window_size)(WindowHandle window, uint& width, uint& height);

    void (*set_window_focus)(WindowHandle window);
    bool (*get_window_focus)(WindowHandle window);

    void (*set_window_alpha)(WindowHandle window, float alpha);
    auto (*get_window_alpha)(WindowHandle window) -> float;

    void (*set_window_title)(WindowHandle window, CString title);
    auto (*get_window_title)(WindowHandle window) -> CString;

    void (*set_clipboard_text)(WindowHandle window, CString text);
    auto (*get_clipboard_text)(WindowHandle window) -> CString;

    void (*set_cursor_mode)(WindowHandle window, CursorMode mode);
    auto (*get_cursor_mode)(WindowHandle window) -> CursorMode;
    void (*set_cursor_pos)(WindowHandle window, float xpos, float ypos);
    void (*get_cursor_pos)(WindowHandle window, float& xpos, float& ypos);

    void (*get_content_scale)(WindowHandle window, float& xscale, float& yscale);
    void (*get_framebuffer_scale)(WindowHandle window, float& xscale, float& yscale);

    bool (*get_window_minimized)(WindowHandle window);

    void (*bind_window_callback)(WindowHandle window, WindowCallback callback);
    void (*query_input_events)(WindowHandle window, WindowInputQuery& query);

    void (*show_window)(WindowHandle window);
    void (*run_in_loop)();
};

using WindowPlugin = Plugin<WindowAPI>;
```

### Project Host & Application Runtime Model

User projects are normally launched through the `lyra` CLI (`lyra edit` / `lyra play`), which loads an `AppAPI` plugin (`lyra-editor` or `lyra-player`), constructs a `Project` host (`Lyra/Runtime/Project.h`), loads user script plugins, binds the core engine layers, and runs `Application`. See [Projects & `lyra` CLI](Projects.md) for the full user workflow.

At the core runtime level, `Application` drives the main loop and dispatches lifecycle events (`AppEvent`):

```mermaid
flowchart LR
    CLI["lyra CLI / Project Host"] -->|"configures & binds"| App["Application Main Loop"]
    App -->|"dispatches AppEvent"| Layers["Modular Layers (Asset, Timing, Input, Render, Scene, Script, UI)"]
    Layers -->|"reads / borrows"| Ctx["AppContext (Services)"]
    Ctx --> GPU["GPUDevice* (Modules/Graphics)"]
    Ctx --> Win["Window* (Modules/Windowing)"]
    Ctx --> Comp["Compiler* (Modules/Compiler)"]
    Ctx --> World["World* & SceneManager*"]
    Ctx --> AMS["AssetServer*"]
```

State and subsystems are shared through `AppContext`, which exposes a non-owning service locator:

- **`Services`**: A non-owning registry storing subsystem pointers (`GPUDevice*`, `GPUSurface*`, `Window*`, `Compiler*`, `World*`, `AssetServer*`, `SceneManager*`, `FrameScheduler*`, `GUIRenderer*`, etc.). Subsystems are queried via `ctx.service<T*>()` or `ctx.try_service<T*>()`.

Applications are composed of modular layers (`AssetLayer`, `TimingLayer`, `InputLayer`, `RenderLayer`, `SceneLayer`, `ScriptLayer`, `UILayer`), each hooking into application lifecycle stages via delegates.

### Standalone Application Setup Example

Most users build project plugins loaded by `lyra edit` / `lyra play` (see [Projects & `lyra` CLI](Projects.md)). If you are embedding Lyra in a custom C++ executable (`add_lyra_executable()`), configure `AppDescriptor` using its fluent setters and bind lifecycle callbacks to `Application`:

```cpp
#include <Lyra/Runtime/Application.h>
#include <Lyra/Graphics/RHITypes.h>

using namespace lyra;

static void on_update(AppContext& ctx)
{
    // query non-owning subsystem pointers from the service locator
    auto* device = ctx.service<GPUDevice*>();
    (void)device;
}

int main()
{
    AppDescriptor desc{};
    desc.with_title("Lyra Engine")
        .with_window_extent(1280, 720)
        .with_graphics_backend(RHIBackend::VULKAN);

    Application app(desc);

    // bind per-frame update callback
    app.bind<AppEvent::UPDATE, &on_update>();

    app.run();
    app.shutdown();
    return 0;
}
```
