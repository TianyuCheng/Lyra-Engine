# Projects & `lyra` CLI

Lyra-Engine separates the reusable engine SDK (`Lyra-Engine`) from user projects. A user project is a self-contained directory holding a manifest (`Project.toml`), source assets, cooked caches, and optional C++ gameplay plugins compiled against the installed SDK.

The **`lyra` CLI** (`Tools/CLI/`) is the unified entry point for editing, running, cooking, and packaging projects.

---

## 1. User Project Anatomy

A typical standalone Lyra project (see [`Samples/HelloWorld/`](../Samples/HelloWorld)) follows this layout:

```text
MyGame/
├── Project.toml        # Project manifest (name, window, renderer, startup scene, plugins)
├── CMakeLists.txt      # Builds the project's C++ plugin via find_package(Lyra-Engine) + lyra_project()
├── Justfile            # Optional task shortcuts (config, build, edit, play, cook, pack)
├── Assets.toml         # Asset registry mapping 64-bit AssetIDs to source & cooked cache paths
├── Source/             # Custom C++ components and [[lyra::system]] gameplay logic
│   └── SpinComponent.h
├── Assets/             # Raw source assets (.obj, .gltf, .png, .scene, .mat, .matshader, .slang)
├── Caches/             # Cooked binary assets, shader cache, and editor layout (imgui.ini)  [git-ignored]
├── Build/              # Compiled project plugin (.dylib / .dll / .so) & generated bindings [git-ignored]
└── Dist/               # Standalone packaged releases produced by `lyra pack`               [git-ignored]
```

### Version Control Guidelines
- **Track**: `Project.toml`, `CMakeLists.txt`, `Justfile`, `Source/`, `Assets/` (including `.import` sidecar metadata files so GUIDs remain stable across machines), and `Assets.toml`.
- **Ignore**: `Build/`, `Caches/`, and `Dist/`.

---

## 2. Project Manifest (`Project.toml`)

Every Lyra project is anchored by a `Project.toml` file (case-insensitive fallback `project.toml`) at the project root. `Project::read_manifest()` (`Lyra/Runtime/Project.h`) parses the following sections:

```toml
[project]
name          = "HelloWorld"
version       = "0.1.0"                 # Used in macOS Info.plist (CFBundleShortVersionString / CFBundleVersion)
bundle_id     = "com.studio.helloworld" # Optional macOS CFBundleIdentifier (defaults to com.lyraengine.<slug>)
startup_scene = "app://Scenes/Main.scene"

[window]
width      = 1280
height     = 720
maximized  = false
fullscreen = false

[rendering]
gfxapi   = "metal"    # Optional: "vulkan", "d3d12", or "metal" (defaults to platform native)
renderer = "forward"  # Optional: "forward", "deferred", or "pathtracer"

[plugins]
# Optional explicit plugin paths (relative to project root or absolute).
# When omitted, Project::load_plugins() auto-discovers plugins in Build/, Binaries/, lib/, and Frameworks/.
paths = ["Build/HelloWorld.dylib"]
```

### Configuration Precedence
Settings are resolved in three layers, where later layers override earlier ones:
1. **Host Defaults** (`lyra-editor` defaults to 1920×1080 maximized with validation & asset watching enabled in `SimulationState::EDIT`; `lyra-player` defaults to 1280×720 in `SimulationState::PLAY` without watching).
2. **`Project.toml` Manifest** (`ProjectConfig::apply_manifest()`).
3. **CLI Flags** (`--gfxapi`, `--renderer`, `--width`, `--height`, `--fullscreen`, `--scene`).

---

## 3. The `lyra` CLI Architecture & Commands

The `lyra` executable (`Tools/CLI/Main.cpp`) operates in two modes:

1. **Developer CLI Mode**: Invokes subcommands (`edit`, `play`, `cook`, `pack`, `version`, `help`).
   - `edit` and `play` dynamically load `lyra-editor` or `lyra-player` (`AppAPI` plugins in `Modules/Toolkit/`) via `AppHost`, initialize `Project`, bind standard engine layers (`AssetLayer` → `TimingLayer` → `InputLayer` → `RenderLayer` → `SceneLayer` → `ScriptLayer`), load project script plugins, and start `Application::run()`.
   - `cook` and `pack` execute in-process headlessly using `JobScheduler` + `FileLoader` + `AssetServer` without creating a window or GPU device.
2. **Packaged Standalone Mode**: On startup, `lyra` checks for a `lyra.package.toml` marker beside the executable (Windows/Linux) or inside `Contents/Resources/` (macOS `.app`). When found, it skips subcommand parsing and boots directly into `lyra-player` with the bundle as project root.

```mermaid
flowchart LR
    CLI["lyra Executable"] --> Check{"lyra.package.toml present?"}
    Check -->|"Yes (Packaged Game)"| Standalone["Load lyra-player Plugin Directly"]
    Check -->|"No (Developer CLI)"| Cmd{"Subcommand"}
    Cmd -->|"edit"| Editor["Load lyra-editor (AppAPI)"]
    Cmd -->|"play"| Player["Load lyra-player (AppAPI)"]
    Cmd -->|"cook"| Cook["Headless AssetServer Cook"]
    Cmd -->|"pack"| Pack["Headless Cook + Stage Dist/"]
```

### Command Reference

#### `lyra edit`
Launches the docked scene editor (`lyra-editor`) with live asset hot-reloading (`AMSWatcher`) and `SimulationState::EDIT`.

```sh
lyra edit [-p <project_dir>] [--gfxapi <vulkan|d3d12|metal>] [--renderer <forward|deferred|pathtracer>]
```

| Flag | Description |
| :--- | :--- |
| `-p, --project <dir>` | Project root directory containing `Project.toml` (defaults to current working directory). |
| `--gfxapi <api>` | Override graphics backend (`vulkan`, `d3d12`, `metal`). |
| `--renderer <name>` | Override renderer plugin (`forward`, `deferred`, `pathtracer`). |
| `-h, --help` | Print editor option help. |

#### `lyra play`
Launches the standalone runtime player (`lyra-player`) in `SimulationState::PLAY`.

```sh
lyra play [-p <project_dir>] [-s <scene>] [--gfxapi <api>] [--renderer <name>] [--width <px>] [--height <px>] [--fullscreen]
```

| Flag | Description |
| :--- | :--- |
| `-p, --project <dir>` | Project root directory (defaults to current working directory). |
| `-s, --scene <path>` | Startup scene (`app://Scenes/Main.scene`, path relative to `Assets/`, or absolute path inside `Assets/`). If omitted, uses `Project.toml`'s `startup_scene`, or auto-discovers the first `.scene` file under `Assets/` alphabetically. |
| `--gfxapi <api>` | Override graphics backend (`vulkan`, `d3d12`, `metal`). |
| `--renderer <name>` | Override renderer plugin (`forward`, `deferred`, `pathtracer`). |
| `--width`, `--height` | Override initial window dimensions (default `1280` × `720`). |
| `--fullscreen` | Launch in fullscreen mode. |
| `-h, --help` | Print player option help. |

#### `lyra cook`
Runs the asset pipeline headlessly to cook raw source assets from `Assets/` into `Caches/` and flush `Assets.toml`.

```sh
lyra cook [-p <project_dir>] [--force] [--purge] [--file <path>]
```

| Flag | Description |
| :--- | :--- |
| `-p, --project <dir>` | Project root directory (defaults to current working directory). |
| `--force` | Force re-import and re-cook of all assets even if up to date. |
| `--purge` | Purge unused asset entries from memory/registry. |
| `--file <path>` | Cook only a single asset (relative to `Assets/` or absolute). |
| `--pack` | Also stage a release package after cooking (equivalent to `lyra pack`). |
| `-h, --help` | Print cooker option help. |

#### `lyra pack`
Cooks project assets (accepting all `lyra cook` flags) and stages a self-contained standalone distribution under `Dist/`.

```sh
lyra pack [-p <project_dir>] [--format <zip|dir>] [-o <out_dir>] [--force] [--purge]
```

| Flag | Description |
| :--- | :--- |
| `--format <zip\|dir>` | Asset packaging format (default `zip`). `zip` packs `packs/sys.zip` and `packs/app.zip` loaded via `FSLoader::PHYSFS`; `dir` copies loose `Engine/Assets/`, `Caches/`, `Assets.toml`, and scene/config files. |
| `-o, --out <dir>` | Override output directory (defaults to `Dist/<ProjectName>.app` on macOS, `Dist/<ProjectName>/` on Windows/Linux). |

#### `lyra version` & `lyra help`
- `lyra version` (`-v`, `--version`): Prints the installed `Lyra-Engine` version.
- `lyra help` (`-h`, `--help`): Prints CLI usage summary.

---

## 4. SDK Installation & CMake Integration

### Installing the Lyra-Engine SDK
From the `Lyra-Engine` repository root, configure and install the SDK using `just install` (which builds only the SDK targets, installs to `~/.local` on macOS/Linux or `%LOCALAPPDATA%/Lyra-Engine` on Windows, registers `Lyra-Engine` in the CMake user package registry, and records a manifest for `just uninstall`):

```sh
just config ninja release
just install                    # or: just install /custom/prefix
```

Alternatively, you can invoke CMake install directly against the configured preset build directory:

```sh
cmake --install Scratch/ninja --config Release --prefix "$HOME/.local"
```

Once installed, the prefix provides:
- `bin/lyra` (and `lyra-bindgen`, plus runtime DLLs on Windows)
- `lib/` (`lyra-engine`, `lyra-editor`, `lyra-player`, RHI/renderer/subsystem plugin libraries)
- `include/Lyra/` (engine public headers and bundled third-party headers; note ImGui headers are intentionally not shipped—use `lyra::ui`)
- `share/Lyra-Engine/Assets/` (engine shaders, shading models, and LUTs)
- `lib/cmake/Lyra-Engine/` (`Lyra-EngineConfig.cmake`, `LyraBindGen.cmake`)

### CMake Helpers for User Projects
External projects locate the SDK with `find_package(Lyra-Engine REQUIRED)` and use the helpers exported by `LyraBindGen.cmake` and `LyraEngineConfig.cmake`:

| Helper | Purpose |
| :--- | :--- |
| `lyra_project(<Name> [HEADERS ...] [SOURCES ...] [MODULE <Mod>] [NO_BINDGEN])` | Defines a C++20 shared library plugin linked to `lyra::engine` with no `lib` prefix, cross-platform RPATHs, and automatic `lyra-bindgen` code generation for reflected components and systems. |
| `lyra_bindgen(<Target> MODULE <Mod> [HEADERS ...] [SOURCES ...] [OUTPUT ...])` | Runs `lyra-bindgen` on existing targets to produce `<Mod>.gen.cpp` (aliased as `lyra_reflect()`). |
| `add_lyra_executable(<Target> <sources...>)` | Creates a custom standalone C++ executable linked to `lyra::engine` with RPATHs (macOS/Linux) or post-build DLL staging (Windows). |

### Project Plugin Discovery & Rules
When `lyra edit` or `lyra play` starts a project:
- If `Project.toml` defines `[plugins] paths = [...]`, `Project::load_plugins()` loads **only** those listed plugins.
- Otherwise, it recursively scans `Build/`, `Binaries/`, `lib/`, and (on macOS bundles) `Contents/Frameworks/` for project shared libraries (skipping `lyra-*`, `libslang*`, `libgfx*`, and `CMakeFiles/`).
- Each plugin is loaded inside a `ScriptRegistry::Scope` token so its systems and reflected components automatically register on load and cleanly unregister on shutdown.
- **Unique Filenames**: Keep project plugin filenames unique across the project and runtime libraries—`lyra pack` rejects collisions in the staged library directory.

---

## 5. Standalone Packaging Details

`lyra pack` builds releases safely using atomic directory replacement:
1. Reserves `<dist>.packing` alongside the output directory and stages the new build into `<dist>.packing/new`.
2. Copies the `lyra` executable renamed to `<ProjectName>` (`.exe` on Windows), runtime libraries (`lyra-engine`, `lyra-player`, RHI/renderer/subsystem modules, `slang`/`gfx`, excluding `lyra-editor`), and project script plugins.
3. Writes a rewritten `project.toml` with updated relative `[plugins].paths` pointing to the staged plugin locations.
4. Packs assets into `packs/sys.zip` and `packs/app.zip` (or stages loose directories for `--format dir`), omitting editor-only files like `imgui.ini`.
5. Writes `lyra.package.toml` (`version = 1`) and, on macOS, generates `Contents/Info.plist`.
6. Atomically swaps the previous release out to `<dist>.packing/previous`, moves the new package into place, and deletes the backup.

> **Important**: Use a dedicated output directory for `lyra pack`. Repacking verifies the `lyra.package.toml` marker and replaces the entire previous package directory, removing any manually added files. Always keep `lyra.package.toml` inside the bundle when relocating a packaged game.

### Packaged Directory Layouts

- **macOS (`Dist/<Name>.app`)**:
  ```text
  <Name>.app/
  └── Contents/
      ├── Info.plist
      ├── MacOS/<Name>
      ├── Frameworks/          # lyra-engine.dylib, lyra-player.dylib, modules, project plugins
      └── Resources/
          ├── lyra.package.toml
          ├── project.toml
          └── packs/           # sys.zip, app.zip (or Engine/Assets + Caches/ + Assets.toml)
  ```
- **Windows (`Dist/<Name>/`)**: `<Name>.exe`, runtime/project `.dll` files, `lyra.package.toml`, `project.toml`, and `packs/` all at the package root.
- **Linux (`Dist/<Name>/`)**: `<Name>`, `lib/` (`.so` runtime & project plugins), `lyra.package.toml`, `project.toml`, and `packs/`.

### Engine Asset Lookup Order (`sys://`)
`Project::resolve_engine_assets_dir()` resolves `Engine/Assets` in priority order:
1. Packaged release bundle (`<exe_dir>/Engine/Assets` or macOS `Contents/Resources/Engine/Assets`).
2. Installed SDK (`<prefix>/share/Lyra-Engine/Assets` or macOS `Lyra.framework/Resources/Assets`).
3. In-tree development repository (walking up parent directories from the executable).
4. Git repository root fallback.

---

## 6. Step-by-Step Tutorial: Creating & Shipping Your First Project

This walkthrough creates a new project from scratch with a custom reflected component and gameplay system, runs it in the editor and player, cooks assets, and packages a standalone build.

### Step 1: Create the Project Directory & Manifest
```sh
mkdir -p MyGame/Source MyGame/Assets/Scenes
cd MyGame
```

Create `Project.toml`:
```toml
[project]
name = "MyGame"
version = "0.1.0"
# startup_scene = "app://Scenes/Main.scene"

[window]
width = 1280
height = 720
maximized = false
fullscreen = false

[rendering]
renderer = "forward"
```

### Step 2: Add a Reflected Component & System
Create `Source/Spinner.h`:
```cpp
#pragma once

#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/Utilities.hpp>

namespace lyra
{
    struct [[lyra::component("Spinner", category = "Gameplay", icon = "LYRA_ICON_TRANSFORM")]] Spinner
    {
        [[lyra::range(-360.0f, 360.0f), lyra::label("Speed (deg/s)")]]
        float speed = 45.0f;

        [[lyra::label("Axis")]]
        Vector3 axis = Vector3(0.0f, 1.0f, 0.0f);
    };

    [[lyra::system(UPDATE, group = "Gameplay/Spinner")]]
    inline void update_spinners(ScriptContext& ctx, Spinner& spinner, TransformLocal& transform)
    {
        ctx.rotate(transform, glm::normalize(spinner.axis), spinner.speed * ctx.dt());
    }
} // namespace lyra
```

### Step 3: Write `CMakeLists.txt`
Create `CMakeLists.txt` using `lyra_project()`:
```cmake
cmake_minimum_required(VERSION 3.21)

project(MyGame VERSION 0.1.0 LANGUAGES CXX)

find_package(Lyra-Engine REQUIRED)

lyra_project(MyGame
  HEADERS
    Source/Spinner.h
)
```

### Step 4: Configure and Build the Project Plugin
Point CMake at your installed Lyra SDK prefix (for example `~/.local`):
```sh
cmake -B Build -S . -DCMAKE_PREFIX_PATH="$HOME/.local"
cmake --build Build
```
This runs `lyra-bindgen` to generate `Build/MyGame.gen.cpp` (inspector UI + `ScriptAPI` registration) and compiles `Build/MyGame.dylib` (or `.dll` / `.so`).

### Step 5: Edit and Play with `lyra`
Launch the editor—your `MyGame` plugin is auto-discovered from `Build/`, and `Spinner` appears in the Inspector's Add Component menu:
```sh
lyra edit -p .
```
Create entities, attach `Spinner`, save your scene to `Assets/Scenes/Main.scene`, then test it in the standalone player:
```sh
lyra play -p . -s app://Scenes/Main.scene
```

### Step 6: Cook Assets and Package a Standalone Release
Cook all assets offline into `Caches/` and `Assets.toml`:
```sh
lyra cook -p .
```
Package a self-contained release under `Dist/`:
```sh
lyra pack -p .
```
You can now run the packaged application directly (`open Dist/MyGame.app` on macOS, or `./Dist/MyGame/MyGame` on Linux/Windows) without the `lyra` SDK installed on the target machine.
