# Lyra Engine

**Lyra Engine** is a cross-platform, rendering-focused C++20 engine built from scratch.

> **Note:** This project is a work in progress—some features may be defined but still under active development. It is developed and maintained by a single person after work. Feedback and contributions are welcome, though response times and development cadence may be slower.

## Highlights

- **Multi-Backend RHI (`Lyra/Graphics/`)**: WebGPU-inspired abstraction with Vulkan, D3D12, Metal, `SoftGPU` (reference rasterizer), and `MockGPU` backends, bindless `GPUResourceTable`, mesh shaders, hardware ray tracing, and Frame Graph synchronization.
- **Slang Shading & Data-Driven Materials (`Lyra/Compiler/`, `Lyra/Rendering/`)**: Unified `.slang` authoring with `[[lyra::...]]` layout attributes, content-addressable `ShaderCache`, and `.matshader` / `IMaterialShader` shading models.
- **Modular Renderers & Features (`Modules/Renderers/`, `Modules/Features/`)**: Hot-swappable `Forward`, `Deferred`, and `PathTracer` renderers composed with pluggable `RenderFeature` modules (GI, GPU-driven visibility, atmosphere, volumetrics, post-processing, Gaussian splats).
- **ECS, Scripting & Assets (`Lyra/Scene/`, `Lyra/Scripting/`, `Lyra/Assets/`)**: EnTT-backed scene hierarchy, `lyra-bindgen` C++ component/system reflection, asynchronous cooked Asset Management System, and `sys://` / `app://` Virtual File System.
- **SDK, Editor & `lyra` CLI (`Tools/CLI/`, `Modules/Toolkit/`)**: Standalone CMake SDK (`find_package(Lyra-Engine REQUIRED)`), plugin-hosted `lyra-editor` and `lyra-player`, offline asset cooking, and standalone `.app` / directory release packaging.

## Gallery

Golden reference captures from the cross-backend RHI regression suite ([`Tests/rhi/`](Tests/rhi/)):

| Volumetric Fog & Shadows | Path Tracing (Multi-Light) | Global Illumination (SSGI) |
| :---: | :---: | :---: |
| [![Volumetric Fog & Shadows](Tests/rhi/volumetric_fog/reference.png)](Tests/rhi/volumetric_fog) | [![Path Tracing (Multi-Light)](Tests/rhi/path_tracer_multilight/reference.png)](Tests/rhi/path_tracer_multilight) | [![Global Illumination (SSGI)](Tests/rhi/ssgi/reference.png)](Tests/rhi/ssgi) |

| Clustered Deferred Lighting | PBR Shading Models & Atmosphere | FFT Ocean & Physical Sky |
| :---: | :---: | :---: |
| [![Clustered Deferred Lighting](Tests/rhi/deferred_renderer_multilight/reference.png)](Tests/rhi/deferred_renderer_multilight) | [![PBR Shading Models & Atmosphere](Tests/rhi/shading_models/reference.png)](Tests/rhi/shading_models) | [![FFT Ocean & Physical Sky](Tests/rhi/ocean/reference.png)](Tests/rhi/ocean) |

## Design

For architecture details and step-by-step tutorials, see the [`Design/`](Design/) directory:

* [Overview](Design/Overview.md)
* [Projects & `lyra` CLI](Design/Projects.md)
* [Graphics & RHI](Design/Graphics.md)
* [Rendering Architecture](Design/Rendering.md)
* [Materials & Shading Models](Design/Materials.md)
* [Asset Management System](Design/Assets.md)
* [Scripting System](Design/Scripting.md)
* [Scene Architecture](Design/Scene.md)
* [UI System & Editor](Design/UISystem.md)
* [Job System](Design/JobSystem.md)
* [Virtual File System](Design/FileSystem.md)
* [Shader Compiler](Design/Compiler.md)
* [Physics System](Design/Physics.md)
* [Audio System](Design/Audio.md)
* [Windowing & Input](Design/Platform.md)

## Build

**Lyra-Engine** uses [CMake](https://cmake.org/) with [vcpkg](https://vcpkg.io/en/) to manage the build system and third-party dependencies, and [just](https://just.systems/) as the task runner for common commands.

Prior to configuring, set the `VCPKG_ROOT` environment variable. Presets are defined in [`CMakePresets.json`](CMakePresets.json) and can be customized via `CMakeUserPresets.json`.

Run `just list` to inspect the available configure and build presets:

```text
Available configure presets:

  "ninja" - Ninja
  "msvc"  - Visual Studio
  "xcode" - Xcode

Available build presets:

  "msvc-debug"    - Visual Studio Debug Build
  "msvc-release"  - Visual Studio Release Build
  "xcode-debug"   - Xcode Debug Build
  "xcode-release" - Xcode Release Build
  "ninja-debug"   - Ninja Debug Build
  "ninja-release" - Ninja Release Build
```

Configure CMake by passing a generator preset and build mode (`debug` or `release`):

```bash
just config msvc  debug  # MSVC, recommended on Windows
just config xcode debug  # Xcode, recommended on macOS
just config ninja debug  # Ninja Multi-Config, recommended on Linux (also works on macOS/Windows)
```

vcpkg automatically installs the dependencies declared in [`vcpkg.json`](vcpkg.json) during configure (the initial install may take a while). The selected preset is cached in `Scratch/config.json` for subsequent commands; use `just switch <debug|release>` to change build mode without reconfiguring.

Build the project:

```bash
just build              # build everything
just build vulkan       # build a specific lyra-* target
```

### Developer Recipes

```bash
just switch release     # switch active build mode (debug / release)
just format             # format C/C++ sources with clang-format (use format-check in CI)
just headers            # regenerate umbrella headers (use headers-check in CI)
just lint               # run repository style & include linter
just clean              # clean build products
```

## Install (SDK)

Install the SDK libraries, headers, engine assets, and `lyra` CLI (`just install` builds only the SDK targets, registers `Lyra-Engine` in the CMake user package registry so external projects can call `find_package(Lyra-Engine REQUIRED)` with no extra flags, and records an install manifest for clean uninstall):

```bash
just install                    # installs to ~/.local (macOS/Linux) or %LOCALAPPDATA%/Lyra-Engine (Windows)
just install /custom/prefix     # install to a custom prefix
just uninstall                  # remove installed SDK files using the saved manifest
```

Make sure `<prefix>/bin` is on your `PATH` to invoke `lyra` directly.

> **SDK UI Note:** The installed SDK intentionally does not ship Dear ImGui headers or raw context accessors. Author plugin UI using `lyra::ui` widgets and let `UILayer` manage the UI context (see [UI System & Editor](Design/UISystem.md)).

## Samples & Projects

`lyra-editor` and `lyra-player` are shared plugins hosted by the installed `lyra` CLI. After running `just install`, try [`Samples/HelloWorld`](Samples/HelloWorld):

```bash
# From Samples/HelloWorld/ (builds the sample plugin first, then launches the CLI)
cd Samples/HelloWorld
just edit
just play
just cook
just pack
```

Or invoke `lyra` directly from the repository root once the sample plugin is built:

```bash
lyra edit -p Samples/HelloWorld
lyra play -p Samples/HelloWorld
lyra cook -p Samples/HelloWorld
lyra pack -p Samples/HelloWorld
```

- `lyra cook` and `lyra pack` run in-process (use `lyra cook` in scripts that previously called `lyra-cooker`).
- `lyra pack` stages a `<ProjectName>.app` bundle under `Dist/` on macOS or `Dist/<ProjectName>/` on Windows and Linux. Keep `lyra.package.toml` inside the bundle when moving a release, use a dedicated output directory (repacking replaces the entire previous package), and keep plugin filenames unique.
- Run `just run app-tests` to exercise plugin startup and teardown headlessly.

See [Projects & `lyra` CLI](Design/Projects.md) for the complete `Project.toml` schema, CLI flags, CMake helpers (`lyra_project()`), and step-by-step project creation tutorial.

## Test

Run the test suite via `just test`, which executes unit tests and cross-backend RHI rendering tests (comparing outputs against reference images via RMSE / pixel diff and generating an HTML report):

```bash
just test                                       # run all unit + RHI tests and generate report
just test unit-tests                            # run only C++ unit tests
just test rhi-tests                             # run only RHI rendering tests
just test pipeline_basic                        # run tests matching "pipeline_basic"
just test --exclude "ray_tracing|path_tracer"   # exclude RHI tests matching regex (unit tests still run)
just test --headless                            # run in headless CI mode
just test --include-long                        # include long-running rendering tests
```

## Author(s)

[Tianyu Cheng](mailto:tianyu.cheng@utexas.edu)
