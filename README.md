# Lyra Engine

**Lyra Engine** is an effort to build a rendering engine from scratch.

NOTE: This project is still a work in progress, some of the features might be defined, but unimplemented.
This is a project develop and maintained by single person. Feedbacks and contributons are welcome, but I
have limited time for this project after work, so please do expect slower response time and development speed.

## Design

For more details in project design and development, please refer to the `Design` directory:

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

**Lyra-Engine** uses [CMake](https://cmake.org/) with [vckpkg](https://vcpkg.io/en/) to
manage the build system and the 3rd party dependencies. To simplify the command line,
we adopt [just](https://just.systems/) as the primary command invoker for a lot of
the commonly used commands.

Prior to build, user must specify environment variable **VCPKG_ROOT**.
User can specify one of the presets from **CMakePresets.json**.
User can also create **CMakeUserPresets.json** to overwrite the default configuration.

Prior to configure, user could run `just list` to query the available build presets.
For example, this is the output from my development machine.

```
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

Selecting from one of the build presets above, user could run one of the following
command to configure cmake. This build reciple contains two parts: generator and build mode.
The generator is from one of the configure presets, and the build mode is either "debug" or "release".

```bash
just config msvc  debug  # use MSVC, recommended on Windows
just config xcode debug  # use Xcode, recommended on MacOS
just config ninja debug  # use Ninja multi-config, recommended on Linux
```

Once the configure command is invoked, vcpkg will automatically install the required
dependencies defined by **vcpkg.json**. Some of the dependencies might take a while
to compile.

The above configure command also caches the user specified preset into `Scratch/config.json`.
This is used for all following `build/test/run` commands. Users can run `config` command again
to update this selected build config.

To build the project, users can use the following command:

```bash
just build              # build everything
just build vulkan       # build specific lyra component (target in `lyra-*` form)
```

## Test

To keep the development process robust, users can run the `testkit` target via `just test`.
This runs both unit tests and RHI rendering tests across backends, automatically comparing rendered outputs against reference images (RMSE / pixel diff) and generating an HTML report.

```bash
just test                   # run all tests and generate report
just test graphics_pipeline # only run tests with "graphics_pipeline" in the test name
just test --exclude "ray_tracing|path_tracer"
```

`--exclude` searches the full RHI test name (for example, `rhi::metal::path_tracer`) with a Python regular expression. Unit tests still run.

## Samples

Editor and Player are shared plugins loaded by the installed `lyra` CLI.
From the repository root, run any of the following commands.

```bash
lyra edit -p Samples/HelloWorld
lyra play -p Samples/HelloWorld
lyra cook -p Samples/HelloWorld
lyra pack -p Samples/HelloWorld
```

The CLI runs `cook` and `pack` in process. Use `lyra cook` in scripts that previously called `lyra-cooker`.
On macOS, `lyra pack` produces a `<ProjectName>.app` bundle under `Dist/`; on Windows and Linux it stages a directory under `Dist/<ProjectName>/`.
Keep `lyra.package.toml` inside the packaged bundle (or beside the packaged executable on Windows/Linux) when moving a game.
Use a dedicated output directory for `lyra pack`. A successful repack replaces
the entire previous package, including any files added by hand. Keep plugin
filenames unique across the project and runtime libraries.
Run `just run app-tests` to exercise plugin startup and teardown headlessly.

### UI migration

Rebuild plugins with the matching SDK. Use `lyra::ui` for widgets and let
`UILayer` manage the UI context. The SDK no longer ships ImGui headers or
exposes raw context accessors. Set `GUIDescriptor::layout_path` to persist
layouts and call `GUIRenderer::has_draw_data()` after `end_frame()` to decide
whether to composite an overlay.

## Install

User can also install the built (release) binary into system directory.
Once installed, other projects can use `find_pacakge(Lyra-Engine)` and
use it from other projects.

```bash
cmake --install Scratch  # copy the built libraries and headers into system directory
```

## Author(s)

[Tianyu Cheng](tianyu.cheng@utexas.edu)
