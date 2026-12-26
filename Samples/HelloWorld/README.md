# HelloWorld

Minimal **Lyra-Engine** standalone project containing custom components, sample meshes, and reflection bindings compiled as a plugin module loaded by `lyra-editor` and `lyra-player`.

## Project Structure

- `Project.toml` — Project manifest (name, window, renderer, optional startup scene & plugin paths)
- `Assets/` — Project assets (meshes, scenes, materials, shaders)
- `Assets.toml` — Asset registry
- `Caches/` — Runtime/cooked asset & shader caches (ignored by git)
- `Build/` — Compiled project plugin (`HelloWorld.dylib` / `.dll` / `.so`, ignored by git)
- `Dist/` — Packaged standalone release output (ignored by git)
- `Source/` — Custom components & systems

## Usage

From `Samples/HelloWorld/`:

```sh
just build     # Configure and build the HelloWorld plugin
just edit      # Launch lyra-editor
just play      # Launch lyra-player
just cook      # Cook assets offline into Caches/ and Assets.toml
just pack      # Cook and package a standalone release under Dist/HelloWorld/
```

(Or pass `LYRA_PREFIX=/path/to/lyra-sdk` / `-DCMAKE_PREFIX_PATH=/path/to/lyra-sdk` for a custom SDK install prefix.)
