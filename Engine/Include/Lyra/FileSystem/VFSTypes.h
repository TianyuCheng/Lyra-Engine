#pragma once

#ifndef LYRA_ENGINE_FILESYSTEM_VFSTYPES_H
#define LYRA_ENGINE_FILESYSTEM_VFSTYPES_H

#include <Lyra/FileSystem/VFSAPI.h>
#include <Lyra/FileSystem/VFSEnums.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct FileLoader
    {
    public:
        explicit FileLoader(FSLoader loader);
        explicit FileLoader(FileLoaderAPI* api, FileLoaderHandle loader);

        void destroy();

        bool exists(FSPath vpath) const;

        usize size(FSPath vpath) const;

        auto open(FSPath vpath) const -> Result<FileHandle>;

        void close(FileHandle file) const;

        template <typename T>
        Result<Vector<T>> read(FSPath vpath) const
        {
            if (!exists(vpath)) {
                return make_unexpected("File does not exist: " + String(vpath ? vpath : ""));
            }
            auto sz = size(vpath);
            if (sz == 0) {
                return Vector<T>{};
            }
            Vector<T> data(sz / sizeof(T), 0);
            if (!api_->read_whole_file(loader, vpath, reinterpret_cast<void*>(data.data()))) {
                return make_unexpected("Failed to read whole file: " + String(vpath ? vpath : ""));
            }
            return data;
        }

        auto read(FileHandle file, void* buffer, usize size) const -> Result<usize>;

        auto seek(FileHandle file, int64_t offset) const -> Result<void>;

        auto mount(FSPath vpath, const Path& path, uint priority) const -> Result<MountHandle>;

        auto mount(FSPath vpath, OSPath path, uint priority) const -> Result<MountHandle>;

        void unmount(MountHandle mount) const;

        FORCE_INLINE auto api() -> FileLoaderAPI* { return api_; }

        FORCE_INLINE auto api() const -> FileLoaderAPI* { return api_; }

        FORCE_INLINE auto handle() -> FileLoaderHandle { return loader; }

        FORCE_INLINE auto handle() const -> FileLoaderHandle { return loader; }

    private:
        FileLoaderAPI*   api_ = nullptr;
        FileLoaderHandle loader;
    };

    struct FilePacker
    {
    public:
        explicit FilePacker(FSPacker packer, OSPath path);
        explicit FilePacker(FilePackerAPI* api, FilePackerHandle packer);

        void destroy();

        auto write(FSPath vpath, void* buffer, usize size) const -> Result<void>;

        auto write(FSPath vpath, const Path& path) const -> Result<void>;

        FORCE_INLINE auto api() -> FilePackerAPI* { return api_; }

        FORCE_INLINE auto api() const -> FilePackerAPI* { return api_; }

        FORCE_INLINE auto handle() -> FilePackerHandle { return packer; }

        FORCE_INLINE auto handle() const -> FilePackerHandle { return packer; }

    private:
        FilePackerAPI*   api_ = nullptr;
        FilePackerHandle packer;
    };

} // namespace lyra

#endif // LYRA_ENGINE_FILESYSTEM_VFSTYPES_H
