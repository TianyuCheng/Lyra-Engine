# Virtual File System (VFS)

The **Virtual File System** (`Lyra/FileSystem/`) decouples asset loading and engine operations from physical disk layouts. It unifies physical directories, mod overlays, and compressed package archives under a single virtual directory hierarchy.

## Core Concepts

### Virtual vs. Native Paths & Protocol Schemes
Lyra strictly differentiates between native OS paths and protocol-qualified virtual paths:

- **`OSPath` / `Path`**: Standard filesystem paths (`const char*` / `std::filesystem::path`), used by cookers, file watchers, and tools that interact directly with the operating system.
- **`FSPath` / `VFSPath`**: Protocol-qualified UTF-8 virtual path strings. Schemes are **strictly required**; bare relative paths without a protocol scheme are rejected.
  - `sys://`: Dedicated domain for engine assets and shaders (e.g., `sys://Shaders/Shading/Standard.slang`).
  - `app://`: Dedicated domain for game project assets (e.g., `app://Textures/wood.png`).

### Loader & Archive Backends (`VFSEnums.h`)
- **`FSLoader::NATIVE`**: Reads directly from mounted OS directories (used during development in `lyra edit`, `lyra play`, and `lyra cook`).
- **`FSLoader::PHYSFS`**: Mounts compressed package archives (`packs/sys.zip`, `packs/app.zip`) seamlessly alongside or instead of loose folders (automatically selected by `Project` when booting a `lyra pack` release bundle).
- **`FSPacker::ZIP` / `FSPacker::PAK`**: Archive writers used by `FilePacker` and `lyra pack` to bundle `sys://` and `app://` trees into single-file archives.

### Mount Points, Domains, and Priority Overlays
The virtual filesystem supports mounting OS directories and package archives into isolated protocol domains. Each mount specifies a protocol scheme/subpath and an integer priority:

```cpp
FileLoader loader(FSLoader::NATIVE);

// Mount engine assets under the sys:// domain
auto engine_mount = loader.mount("sys://", "Lyra/Engine/Assets", 0);

// Mount base project assets under the app:// domain
auto base_mount   = loader.mount("app://", "MyGame/Assets", 0);

// Mount cooked caches or patch overlays at higher priority within app://
auto cache_mount  = loader.mount("app://", "MyGame/Caches", 1);
auto patch_mount  = loader.mount("app://", "MyGame/Patches", 10);
```

### Domain Isolation Policy
Protocol domains are strictly isolated:
- Queries targeting `sys://...` only resolve against `sys://` mounts.
- Queries targeting `app://...` only resolve against `app://` mounts and **never** fall back to `sys://`.
- Bare relative paths (e.g., `textures/wood.png` or `/assets/...`) without a scheme are rejected.
- Higher-priority mounts within the same domain shadow lower-priority mounts (for example, `Caches/` at priority `1` overlays `Assets/` at priority `0`).

## Plugin Interfaces

File system implementations are exposed as modular plugins through `FileLoaderAPI` and `FilePackerAPI`:

### `FileLoaderAPI`
Defines stream reading, queries, and mount handling (`Lyra/FileSystem/VFSAPI.h`):

```cpp
struct FileLoaderAPI
{
    CString (*get_api_name)();

    bool (*create_loader)(FileLoaderHandle& loader);
    bool (*delete_loader)(FileLoaderHandle loader);

    auto (*sizeof_file)(FileLoaderHandle loader, FSPath path) -> usize;
    bool (*exists_file)(FileLoaderHandle loader, FSPath path);

    bool (*open_file)(FileLoaderHandle loader, FileHandle& handle, FSPath path);
    void (*close_file)(FileLoaderHandle loader, FileHandle handle);

    bool (*read_file)(FileLoaderHandle loader, FileHandle handle, void* buffer, usize size, usize& bytes_read);
    bool (*seek_file)(FileLoaderHandle loader, FileHandle handle, int64_t offset);
    bool (*read_whole_file)(FileLoaderHandle loader, FSPath path, void* data);

    bool (*mount)(FileLoaderHandle loader, MountHandle& handle, FSPath vpath, OSPath path, uint priority);
    bool (*unmount)(FileLoaderHandle loader, MountHandle handle);
};
```

### `FilePackerAPI`
Defines archive writing and package generation:

```cpp
struct FilePackerAPI
{
    CString (*get_api_name)();

    bool (*create_packer)(FilePackerHandle& packer, OSPath path);
    void (*delete_packer)(FilePackerHandle packer);

    bool (*write)(FilePackerHandle packer, FSPath path, void* buffer, usize size);
};
```

## Runtime Wrappers (`FileLoader` & `FilePacker`)

Engine subsystems interact with VFS through high-level C++ wrappers returning `Result<T>` for recoverable I/O operations (`Lyra/FileSystem/VFSTypes.h`):

- **`FileLoader`**: Provides stream-based file reading (`open()`, `read(handle, ...)`, `seek()`, `close()`), existence/size checks (`exists()`, `size()`), and convenient bulk reading (`read<T>(vpath) -> Result<Vector<T>>`).
- **`FilePacker`**: Writes raw buffers or disk files into a `.zip` or `.pak` archive via `write(vpath, buffer, size)` or `write(vpath, os_path)`.

During runtime, `AssetServer` supplies an active `FileLoader*` to each asset loader, keeping asset parsing code completely decoupled from whether files live on disk or inside a packaged `.zip` archive.

## Practical Example: Mounting, Reading & Packing Files

### Mounting Directories and Reading Files
```cpp
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

void vfs_read_example()
{
    // 1. Initialize native filesystem loader
    FileLoader vfs(FSLoader::NATIVE);

    // 2. Mount project directory to the app:// domain
    auto mount = vfs.mount("app://", "MyGame/Assets", 0);
    if (!mount) {
        spdlog::error("Mount failed: {}", mount.error());
        vfs.destroy();
        return;
    }

    // 3. Check existence and bulk-read with mandatory scheme
    if (vfs.exists("app://Textures/wood.png")) {
        auto texture_bytes = vfs.read<uint8_t>("app://Textures/wood.png");
        if (texture_bytes) {
            spdlog::info("Read {} bytes.", texture_bytes->size());
        } else {
            spdlog::error("Read failed: {}", texture_bytes.error());
        }
    }

    // 4. Unmount and release loader
    vfs.unmount(*mount);
    vfs.destroy();
}
```

### Packing Assets into a ZIP Archive
```cpp
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Utilities/Logger.h>

using namespace lyra;

void vfs_pack_example()
{
    FilePacker packer(FSPacker::ZIP, "Dist/packs/app.zip");

    if (auto res = packer.write("app://Assets.toml", Path("MyGame/Assets.toml")); !res) {
        spdlog::error("Failed to pack Assets.toml: {}", res.error());
    }
    if (auto res = packer.write("app://Scenes/Main.scene", Path("MyGame/Assets/Scenes/Main.scene")); !res) {
        spdlog::error("Failed to pack scene: {}", res.error());
    }

    packer.destroy();
}
```
