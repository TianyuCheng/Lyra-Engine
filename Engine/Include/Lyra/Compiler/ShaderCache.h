#pragma once

#ifndef LYRA_ENGINE_COMPILER_SHADERCACHE_H
#define LYRA_ENGINE_COMPILER_SHADERCACHE_H

#include <Lyra/Compiler/SLCEnums.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/Assets/Format/ShaderAsset.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Sync.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Configuration descriptor for ShaderCache.
     */
    struct ShaderCacheDescriptor
    {
        Path           cache_dir     = {};
        Vector<String> search_dirs   = {"sys://Shaders", "app://Shaders"};
        String         compiler_tag  = "Slang";
        CompileFlags   compile_flags = CompileFlag::NONE;
        bool           read_only     = false;
        bool           enabled       = true;
    };

    /**
     * @brief Content-addressable disk cache for compiled ShaderAsset artifacts.
     *
     * Stores per-target .shader binaries under a platform/XDG-compliant cache
     * directory outside the source tree (`<cache_dir>/<target>/<hash>.shader`).
     */
    struct ShaderCache
    {
    public:
        explicit ShaderCache(const ShaderCacheDescriptor& descriptor = {});

        /**
         * @brief Returns the default platform / XDG-compliant shader cache directory.
         */
        static Path default_cache_dir();

        /**
         * @brief Returns the subdirectory name for a given CompileTarget.
         */
        static auto target_subdir(CompileTarget target) -> StringView;

        bool is_enabled() const { return enabled; }
        bool is_read_only() const { return read_only; }

        auto cache_dir() const -> const Path& { return root_dir; }

        /**
         * @brief Compute a deterministic 128-bit hex key from source, transitive includes, defines, target, and entry points.
         */
        auto compute_key(
            FileLoader*              loader,
            CompileTarget            target,
            const CompileDescriptor& desc,
            View<StringView>         entry_points) const -> Result<String>;

        /**
         * @brief Look up a cached ShaderAsset on disk by target and content key.
         */
        auto lookup(CompileTarget target, StringView key) const -> Result<ShaderAsset>;

        /**
         * @brief Atomically write a compiled ShaderAsset to the disk cache.
         */
        auto store(CompileTarget target, StringView key, const ShaderAsset& asset) const -> Result<void>;

        /**
         * @brief Remove all cached .shader files from the cache directory.
         */
        auto clear() const -> Result<void>;

        /**
         * @brief Return bytecode and reflected layout metadata for a file or generated module.
         * A null cache compiles in memory only.
         */
        static auto compile(
            ShaderCache*             cache,
            Compiler                 compiler,
            FileLoader*              loader,
            CompileTarget            target,
            const CompileDescriptor& desc,
            View<StringView>         entry_points) -> Result<ShaderAsset>;

    private:
        Path           root_dir;
        Vector<String> search_dirs;
        String         compiler_tag  = "Slang";
        CompileFlags   compile_flags = CompileFlag::NONE;
        bool           read_only     = false;
        bool           enabled       = true;
        mutable Mutex  mutex;
    };

} // namespace lyra

#endif // LYRA_ENGINE_COMPILER_SHADERCACHE_H
