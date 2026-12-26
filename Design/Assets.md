# Asset Management System (AMS)

The **Asset Management System (AMS)** manages the lifecycle of engine assets, including discovery, preprocessing (cooking), asynchronous loading, serialization, offline preview rendering, and reference-counted memory management.

## Core Architecture

The system is built around several key components:

1. **AssetServer**: The central orchestrator that manages loading requests, maintains the active asset cache, coordinates worker tasks through the `JobSystem`, and triggers hot-reloading.
2. **AssetRegistry**: A persistent database (TOML `Assets.toml` or binary `.bin`) that maps 64-bit GUIDs (`AssetID`) to source paths and cooked cache paths (`cooked_path`), while maintaining the asset dependency graph. It can also be rebuilt by scanning `.import` files on disk.
3. **Processors**: Modular interfaces for asset handling:
   - **`AssetLoaderAPI`**: Loads cooked binary files into runtime C++ memory structures.
   - **`AssetCookerAPI`**: Preprocesses raw source assets into optimized binary blobs and generates `.import` metadata JSON files.
   - **`AssetSaverAPI`**: Serializes in-memory assets back to disk in the OS filesystem.
   - **`AssetPreviewAPI`**: Renders offline preview scenes and thumbnails into the asset cache.
4. **AMSWatcher**: A background filesystem watcher that monitors the source asset directory for modifications, renames, and deletions.

## Asset Lifecycle

```mermaid
flowchart LR
    Raw["Raw Source (.png, .gltf, .slang)"] -->|"AssetCookerAPI::process()"| Cooked["Cooked Cache + .import JSON"]
    Cooked -->|"AssetRegistry (Assets.toml)"| Server["AssetServer::load_asset()"]
    Server -->|"JobSystem"| Loader["AssetLoaderAPI::load()"]
    Loader --> Handle["Result<AssetHandle<T>> (Ref Counted)"]
    Handle -->|"get_asset()"| Pin["Ref<const T> (Pinned Snapshot)"]
    Handle -->|"unload -> ref == 0"| Purge["AssetServer::purge()"]
```

### 1. Importing & Cooking
Before a raw file (e.g., `.png`, `.gltf`, `.obj`) can be used by the engine, it must be cooked into an engine-ready binary format:
- Cooker plugins implement `AssetCookerAPI::process` to convert source files into cached binary blobs under `Caches/`.
- Cooking generates a companion `.import` JSON file storing the asset's GUID, type UUID, and dependency records.
- Asynchronous imports are scheduled via `AssetServer::import_asset()` or run offline with `lyra cook` (see [Projects & `lyra` CLI](Projects.md)).

### 2. Handles, Reference Counting & Pinned Reads
Assets are referenced through type-safe `AssetHandle<T>`, which wraps a 64-bit `AssetID` (GUID):
- `load_asset<T>()` returns `Result<AssetHandle<T>>` and increments the asset's reference count.
- `get_asset(handle)` returns `Ref<const T>` (a pinned, read-only shared pointer), or `nullptr` if the background load has not finished yet. Because callers receive a pinned `Ref<const T>`, in-flight readers remain safe across hot reloads, deletes, and purges for as long as the `Ref` is held.
- `unload_asset(handle)` decrements the reference count; `clone_asset(handle)` increments it.
- When the reference count reaches zero, the asset becomes eligible for reclamation via `AssetServer::purge()`.
- Call `AssetServer::shutdown()` before tearing down `JobScheduler` and `FileLoader` so the watcher stops and in-flight jobs drain cleanly.

### 3. Asynchronous Loading
Asset loading is asynchronous by default:
- Calling `load_asset()` checks whether the asset is already resident in memory.
- If not, the server allocates a tracking record and queues a background loading job via `JobSystem`.
- `get_asset()` returns `nullptr` until the background task completes and populates the data.

### 4. Saving & Serialization
Assets created or modified at runtime can be written back to disk via `AssetServer::save_asset()` (returning `Result<void>`), which delegates to the registered `AssetSaverAPI` for that asset type.

### 5. File Operations & Hot-Reloading
The `AssetServer` provides APIs to manage assets while keeping metadata in sync:
- `move_asset()` renames or relocates source files along with their `.import` metadata, updating registry paths.
- `delete_asset()` removes source files, `.import` metadata, and cached data, unregistering the asset from the database.
- When directory watching is enabled (`AMSDescriptor::watch = true`), file modifications trigger automatic re-cooking and runtime updates via `reload_asset()`.

## Asset Dependencies & Secondary Assets

The AMS supports a declarative dependency graph for external references and secondary assets extracted from container files.

### Container Files and Secondary Assets
Container formats like glTF, OBJ, or scene packages often contain multiple logical resources (meshes, materials, textures, skeletons, animation clips). During cooking, these are saved as distinct secondary assets in the cache rather than being packed into an opaque monolith.

### Built-In Asset Modules (`Modules/Assets/`)
Cookers, loaders, and savers are implemented as modular plugins under `Modules/Assets/` for:
- `Mesh`, `Model`, `Material` (`.mat`, `.matshader`), `Texture`, `Shader` (`.shader`), `Scene`, `GaussianSplat`, and `Preview`.

Dependencies are stored in the parent asset's `.import` file:

```json
{
  "guid": 12345678,
  "type": "dda828d0-0003-4c32-a110-1829a9c8f003",
  "dependencies": [
    {
      "name": "mesh/0",
      "guid": 87654321,
      "type": "a9c372f8-0001-4f6e-9821-3810a9c8f001",
      "path": "meshes/87654321.mesh"
    }
  ]
}
```

Cooker plugins use `AssetDependencyScope` to deterministically resolve GUIDs across re-imports and commit dependency metadata:

```cpp
AssetDependencyScope scope(metadata, source_path, caches_root);
AssetID mesh_id = scope.resolve(parent_guid, "mesh/0", MeshAsset::type, "meshes/87654321.mesh");
scope.commit();
```

### Recursive Loading & Unloading
When `AssetServer` loads a parent asset:
1. It queries the `AssetRegistry` for the parent's recorded dependencies.
2. It recursively invokes `load_asset()` for each dependency.
3. When the parent asset's reference count drops to zero, the server recursively decrements the reference counts of all dependencies, ensuring that shared sub-resources are released only when no longer referenced.

## API Interfaces

### AssetConfigContext
Context passed to configure asset loaders, cookers, and processors.
```cpp
struct AssetConfigContext
{
    AssetServer* server    = nullptr; ///< Pointer to parent AssetServer
    const void*  desc_data = nullptr; ///< Pointer to type-specific descriptor struct
    usize        desc_size = 0;       ///< Descriptor byte size for safety validation
    AssetTypeID  desc_type = {};      ///< Descriptor UUID for type checking
};
```

### AssetLoaderAPI
Defines how to take a binary file and construct an in-memory C++ asset.
```cpp
struct AssetLoaderAPI
{
    void (*configure)(const AssetConfigContext& context);
    void* (*load)(FileLoader* loader, FSPath path);
    void (*unload)(void* data);
    uint (*get_supported_extensions)(CString* extensions);
};
```

### AssetCookerAPI
Defines how to take a source file and produce a cooked binary file + metadata.
```cpp
struct AssetCookerAPI
{
    void (*configure)(const AssetConfigContext& context);
    bool (*process)(JSON& metadata, OSPath source_path, OSPath caches_root);
    uint (*get_supported_extensions)(CString* extensions);
};
```

### AssetSaverAPI
Defines how to serialize an in-memory asset back to disk.
```cpp
struct AssetSaverAPI
{
    void (*configure)(const AssetConfigContext& context);
    bool (*save)(const void* asset, OSPath path);
    uint (*get_supported_extensions)(CString* extensions);
};
```

### AssetPreviewAPI
Defines how to render offline preview scenes and generate thumbnail images.
```cpp
struct AssetPreviewAPI
{
    void (*configure)(const AssetConfigContext& context);
    PreviewTexture (*render_scene)(const PreviewScene& scene);
    Future<Path> (*generate_thumbnail)(const PreviewScene& scene, JSON& metadata);
    void (*flush)();
};
```

## Practical Example: Defining & Loading a Custom Asset

The following example defines a custom asset type with an inline loader, registers it with `AssetServer`, handles `Result<T>` returns, and reads the loaded data through a pinned `Ref<const T>`:

```cpp
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/JobSystem/JobScheduler.h>

using namespace lyra;

// 1. Define the custom asset structure
struct TextFileAsset
{
    static constexpr CString     name = "TextFileAsset";
    static constexpr AssetTypeID type = make_uuid("11223344-5566-7788-99aa-bbccddeeff00");

    String content;

    static auto loader() -> AssetLoaderAPI
    {
        return AssetLoaderAPI{
            .configure = nullptr,
            .load = [](FileLoader* loader, FSPath path) -> void* {
                auto data = loader->read<char>(path);
                if (!data) {
                    return nullptr;
                }
                auto* asset = new TextFileAsset();
                asset->content = String(data->begin(), data->end());
                return asset;
            },
            .unload = [](void* data) {
                delete static_cast<TextFileAsset*>(data);
            },
            .get_supported_extensions = [](CString* exts) -> uint {
                if (exts) exts[0] = ".txt";
                return 1;
            },
        };
    }
};

// 2. Initialize AMS and load the asset
void load_example()
{
    JobScheduler::init();

    FileLoader vfs(FSLoader::NATIVE);
    if (auto mount = vfs.mount("app://", "MyGame/Assets", 0); !mount) {
        spdlog::error("Mount failed: {}", mount.error());
        JobScheduler::shutdown();
        return;
    }

    AMSDescriptor desc{};
    desc.registry        = "MyGame/Assets.toml";
    desc.app.assets_path = "MyGame/Assets";
    desc.app.caches_path = "MyGame/Caches";
    desc.loader          = &vfs;

    {
        AssetServer ams(desc);
        ams.register_asset<TextFileAsset>();

        // Queue asynchronous load using mandatory app:// scheme
        auto handle = ams.load_asset<TextFileAsset>("app://data/intro.txt");
        if (!handle) {
            spdlog::error("Failed to queue asset load: {}", handle.error());
        } else {
            // Returns pinned Ref<const TextFileAsset> (nullptr while background load is in flight)
            if (Ref<const TextFileAsset> asset = ams.get_asset(*handle)) {
                spdlog::info("Loaded: {}", asset->content);
            }

            // Decrement reference count when finished
            ams.unload_asset(*handle);
        }

        // Drain in-flight worker tasks before tearing down FileLoader and JobScheduler
        ams.shutdown();
    }

    vfs.destroy();
    JobScheduler::shutdown();
}
```
