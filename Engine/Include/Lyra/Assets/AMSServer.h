#pragma once

#ifndef LYRA_ENGINE_ASSETS_AMSSERVER_H
#define LYRA_ENGINE_ASSETS_AMSSERVER_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/FileSystem/VFSEnums.h>
#include <Lyra/FileSystem/VFSUtils.h>

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/UUID.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Handle.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Promise.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Pipeline status and metrics.
     */
    struct AssetPipelineStats
    {
        uint   pending_count   = 0;
        uint   completed_count = 0;
        uint   failed_count    = 0;
        String current_asset   = "";
        bool   watching        = false;
    };

    /**
     * @brief Lightweight read-only summary of an asset entry in the AssetRegistry.
     */
    struct AssetRegistryInfo
    {
        AssetID     guid = 0;
        AssetTypeID type = 0;
        String      path;
    };

    using AssetReloadCallback      = Function<void(AssetID, AssetTypeID)>;
    using FileSystemChangeCallback = Function<void()>;

    /**
     * @brief The AssetServer manages engine assets with a reference counting policy based on handles.
     */
    struct AssetServer
    {
    public:
        explicit AssetServer(const AMSDescriptor& descriptor);
        virtual ~AssetServer();

        AssetServer(const AssetServer&)            = delete;
        AssetServer& operator=(const AssetServer&) = delete;
        AssetServer(AssetServer&&) noexcept;
        AssetServer& operator=(AssetServer&&) noexcept;

        /**
         * @brief Internal detection for cooker support.
         */
        template <typename T, typename = void>
        struct has_cooker : std::false_type
        {
        };

        template <typename T>
        struct has_cooker<T, std::void_t<decltype(T::cooker())>> : std::true_type
        {
        };

        /**
         * @brief Internal detection for saver support.
         */
        template <typename T, typename = void>
        struct has_saver : std::false_type
        {
        };

        template <typename T>
        struct has_saver<T, std::void_t<decltype(T::saver())>> : std::true_type
        {
        };

        /**
         * @brief Purge unloaded assets.
         */
        void purge();

        /**
         * @brief Flush dirty registry to disk.
         */
        void flush();

        /**
         * @brief Stop background producers (watcher), reject new jobs, and wait for in-flight work.
         *
         * Safe to call multiple times. Must be called before JobScheduler and FileLoader are shut down.
         */
        void shutdown();

        /**
         * @brief Register a loader for an asset type.
         * If the asset type also provides a cooker() method, it will be registered automatically.
         */
        template <typename AssetType>
        void register_asset(AssetConfigContext context = {})
        {
            register_loader_api(AssetType::type, AssetType::name, AssetType::loader(), context);

            // automatically register cooker if provided by the AssetType
            if constexpr (has_cooker<AssetType>::value) {
                register_asset<AssetType, AssetType>(context);
            }

            // automatically register saver if provided by the AssetType
            if constexpr (has_saver<AssetType>::value) {
                register_saver<AssetType>(context);
            }
        }

        template <typename AssetType, typename DescType>
        requires(!std::is_same_v<std::decay_t<DescType>, AssetConfigContext>)
        void register_asset(const DescType& desc)
        {
            AssetConfigContext ctx{
                .server    = this,
                .desc_data = &desc,
                .desc_size = sizeof(DescType),
                .desc_type = DescType::type};
            register_asset<AssetType>(ctx);
        }

        /**
         * @brief Register a cooker for an asset type from a specific source format.
         */
        template <typename AssetType, typename CookerType>
        void register_asset(AssetConfigContext context = {})
        {
            register_cooker_api(AssetType::type, AssetType::name, CookerType::cooker(), context);
        }

        template <typename AssetType, typename CookerType, typename DescType>
        requires(!std::is_same_v<std::decay_t<DescType>, AssetConfigContext>)
        void register_asset(const DescType& desc)
        {
            AssetConfigContext ctx{
                .server    = this,
                .desc_data = &desc,
                .desc_size = sizeof(DescType),
                .desc_type = DescType::type};
            register_asset<AssetType, CookerType>(ctx);
        }

        /**
         * @brief Register a saver for an asset type.
         */
        template <typename AssetType>
        void register_saver(AssetConfigContext context = {})
        {
            register_saver_api(AssetType::type, AssetType::name, AssetType::saver(), context);
        }

        template <typename AssetType, typename DescType>
        requires(!std::is_same_v<std::decay_t<DescType>, AssetConfigContext>)
        void register_saver(const DescType& desc)
        {
            AssetConfigContext ctx{
                .server    = this,
                .desc_data = &desc,
                .desc_size = sizeof(DescType),
                .desc_type = DescType::type};
            register_saver<AssetType>(ctx);
        }

        /**
         * @brief Get a pinned, read-only reference to a loaded asset version.
         *        Returns nullptr if not loaded. The referenced data remains valid
         *        across hot reloads, deletes, and purges for as long as the Ref is held.
         */
        template <typename AssetType>
        Ref<const AssetType> get_asset(AssetHandle<AssetType> handle)
        {
            auto ref = get_asset(AssetType::type, handle);
            if (!ref) return nullptr;
            return std::static_pointer_cast<const AssetType>(ref);
        }

        /**
         * @brief Load an asset and increment its handle reference count.
         */
        template <typename AssetType>
        Result<AssetHandle<AssetType>> load_asset(FSPath path)
        {
            auto handle = load_asset(AssetType::type, path);
            if (!handle) {
                return make_unexpected(handle.error());
            }
            return AssetHandle<AssetType>{handle->guid};
        }

        /**
         * @brief Load an asset by its GUID and increment its handle reference count.
         */
        template <typename AssetType>
        Result<AssetHandle<AssetType>> load_asset(AssetID guid)
        {
            auto handle = load_asset(AssetType::type, guid);
            if (!handle) {
                return make_unexpected(handle.error());
            }
            return AssetHandle<AssetType>{handle->guid};
        }

        /**
         * @brief Decrement the reference count for an asset handle.
         */
        template <typename AssetType>
        void unload_asset(AssetHandle<AssetType> handle)
        {
            unload_asset(AssetType::type, handle);
        }

        /**
         * @brief Increment the reference count for an asset handle.
         */
        template <typename AssetType>
        AssetHandle<AssetType> clone_asset(AssetHandle<AssetType> handle)
        {
            clone_asset(AssetType::type, handle);
            return handle;
        }

        /**
         * @brief Save a loaded asset by its handle to an OS filesystem path.
         */
        template <typename AssetType>
        Result<void> save_asset(AssetHandle<AssetType> handle, OSPath path)
        {
            auto asset = get_asset(handle);
            if (!asset) {
                spdlog::error("Cannot save asset: handle not loaded or invalid");
                return make_unexpected("Cannot save asset: handle not loaded or invalid");
            }
            return save_asset(AssetType::type, asset.get(), path);
        }

        /**
         * @brief Save an in-memory asset to an OS filesystem path.
         */
        template <typename AssetType>
        Result<void> save_asset(const AssetType& asset, OSPath path)
        {
            return save_asset(AssetType::type, &asset, path);
        }

        /**
         * @brief Get the GUID associated with an asset path.
         */
        AssetID get_guid(FSPath path) const;

        /**
         * @brief Get the virtual asset path associated with a GUID.
         */
        auto get_path(AssetID guid) const -> String;

        /**
         * @brief List all registered assets, optionally filtered by AssetTypeID.
         */
        auto list_assets(Optional<AssetTypeID> type_filter = std::nullopt) const -> Vector<AssetRegistryInfo>;

        /**
         * @brief Register or update an asset entry in the registry.
         */
        void register_asset_entry(AssetID guid, const Path& path, AssetTypeID type_id, const Vector<AssetID>& dependencies = {}, const Path& cooked_path = {});

        /**
         * @brief Preprocess asset into engine compatible format.
         */
        auto import_asset(const Path& path, bool force = false) -> Future<Result<AssetID>>;

        /**
         * @brief Delete an asset (source file, .import metadata, cache) and unregister it.
         * @param path Asset path (can be relative to assets root or absolute).
         * @return Result<void> indicating success or error.
         */
        auto delete_asset(const Path& path) -> Result<void>;

        /**
         * @brief Delete an asset by its GUID (source file, .import metadata, cache) and unregister it.
         * @param guid Asset GUID.
         * @return Result<void> indicating success or error.
         */
        auto delete_asset(AssetID guid) -> Result<void>;

        /**
         * @brief Move or rename an asset (including source file and .import metadata) and update registry.
         * @param source_path Path to source asset (relative to assets root or absolute).
         * @param destination_path Path to destination asset or target directory.
         * @return Result<void> indicating success or error.
         */
        auto move_asset(const Path& source_path, const Path& destination_path) -> Result<void>;

        /**
         * @brief Move or rename an asset by GUID (including source file and .import metadata) and update registry.
         * @param guid GUID of the asset to move.
         * @param destination_path Destination path (file or directory).
         * @return Result<void> indicating success or error.
         */
        auto move_asset(AssetID guid, const Path& destination_path) -> Result<void>;

        /**
         * @brief Duplicate an asset file or managed asset directory with fresh unique GUIDs.
         * @param source_path Path to source asset or directory.
         * @param destination_path Path to destination file or directory (must not exist).
         * @return Result<void> indicating success or error.
         */
        auto duplicate_asset(const Path& source_path, const Path& destination_path) -> Result<void>;

        /**
         * @brief Hot-reload an asset that is currently loaded in memory.
         */
        void reload_asset(AssetID guid);

        /**
         * @brief Resolve the effective load path for an asset (cooked cache path if available, or resolved from .import/convention).
         */
        auto resolve_load_path(AssetTypeID type_id, AssetID guid) -> String;

        /**
         * @brief Re-import/cook all recognized assets found in the assets directory.
         */
        void reimport_all(bool force = false);

        /**
         * @brief Enable or disable the active directory watcher.
         */
        void set_watching(bool enable);

        /**
         * @brief Check whether the directory watcher is currently active.
         */
        bool is_watching() const;

        /**
         * @brief Get current pipeline cooking metrics and status.
         */
        auto get_pipeline_stats() const -> AssetPipelineStats;

        /**
         * @brief Check if an extension has a registered cooker.
         */
        bool has_cooker_for(const Path& path) const;

        /**
         * @brief Resolve an asset path (relative or absolute) to a full path and relative path to assets root.
         */
        auto resolve_asset_path(const Path& path) const -> std::pair<Path, Path>;

        /**
         * @brief Poll and dispatch queued pipeline events on the main thread.
         */
        void poll_events();

        /**
         * @brief Generate a preview/thumbnail for an asset from a preview scene and write to cache.
         * @return Future<Path> resolving to relative thumbnail path, or empty path on failure.
         */
        auto preview(const PreviewScene& scene, JSON& metadata) -> Future<Path>;

        /**
         * @brief Set callback for hot-reloaded assets.
         */
        void set_on_asset_reloaded(AssetReloadCallback callback);

        /**
         * @brief Set callback for external filesystem modifications.
         */
        void set_on_filesystem_changed(FileSystemChangeCallback callback);

        /**
         * @brief Monotonically increasing revision bumped on registry/filesystem mutations.
         */
        ulong get_revision() const;
        /// Invalidate directory indexes after an external copy that has no cooker.
        void notify_source_changed();

    private:
        void register_loader_api(AssetTypeID type_id, StringView type_name, AssetLoaderAPI loader, AssetConfigContext context);
        void register_cooker_api(AssetTypeID type_id, StringView type_name, AssetCookerAPI cooker, AssetConfigContext context);
        void register_saver_api(AssetTypeID type_id, StringView type_name, AssetSaverAPI saver, AssetConfigContext context);

        auto get_asset(AssetTypeID type_id, RawAssetHandle handle) -> Ref<const void>;
        auto load_asset(AssetTypeID type_id, FSPath path) -> Result<RawAssetHandle>;
        auto load_asset(AssetTypeID type_id, AssetID guid) -> Result<RawAssetHandle>;
        void unload_asset(AssetTypeID type_id, RawAssetHandle handle);
        void clone_asset(AssetTypeID type_id, RawAssetHandle handle);
        auto save_asset(AssetTypeID type_id, const void* asset, OSPath path) -> Result<void>;

    private:
        friend struct AssetDuplicationTransaction;
        struct Impl;
        Own<Impl> impl;
    };

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_AMSSERVER_H
