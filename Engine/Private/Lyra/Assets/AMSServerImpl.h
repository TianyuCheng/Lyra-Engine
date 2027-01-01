#pragma once

#ifndef LYRA_PRIVATE_ASSETS_AMSSERVER_IMPL_H
#define LYRA_PRIVATE_ASSETS_AMSSERVER_IMPL_H

#include <Lyra/Utilities/Sync.h>

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Assets/AMSWatcher.h>
#include <Lyra/Assets/AMSRegistry.h>

namespace lyra
{
    struct AssetServer::Impl
    {
        struct AssetVersion
        {
            void* data               = nullptr;
            void (*unload_fn)(void*) = nullptr;
            ulong generation         = 0;

            AssetVersion(void* in_data, void (*in_unload)(void*), ulong in_gen)
                : data(in_data), unload_fn(in_unload), generation(in_gen) {}

            ~AssetVersion()
            {
                if (data && unload_fn) {
                    unload_fn(data);
                }
            }

            AssetVersion(const AssetVersion&)            = delete;
            AssetVersion& operator=(const AssetVersion&) = delete;
            AssetVersion(AssetVersion&&)                 = delete;
            AssetVersion& operator=(AssetVersion&&)      = delete;
        };

        enum struct AssetLoadState : uint8_t
        {
            Pending,
            Ready,
            Failed,
        };

        struct AssetRecord
        {
            Ref<AssetVersion> current;
            ulong             generation = 0;
            Atomic<uint>      refcnt     = 0;
            AssetLoadState    state      = AssetLoadState::Pending;
        };

        struct CompletedVersion
        {
            AssetID           guid       = 0;
            AssetTypeID       type_id    = 0;
            ulong             generation = 0;
            Ref<AssetVersion> version;
        };

        struct AssetProcessor
        {
            String                         type_name;
            AssetTypeID                    type_id;
            AssetLoaderAPI                 loader;
            Optional<AssetSaverAPI>        saver;
            List<AssetCookerAPI>           cookers; // storage for cookers (stable pointers)
            Own<SharedMutex>               mutex;
            HashMap<AssetID, AssetRecord*> assets;

            AssetProcessor() : mutex(std::make_unique<SharedMutex>()) {}
            AssetProcessor(const AssetProcessor&)                      = delete;
            AssetProcessor(AssetProcessor&& other) noexcept            = default;
            AssetProcessor& operator=(const AssetProcessor&)           = delete;
            AssetProcessor& operator=(AssetProcessor&& other) noexcept = default;
        };

        explicit Impl(AssetServer* in_owner, const AMSDescriptor& in_descriptor);
        ~Impl();

        void register_loader_api(AssetTypeID type_id, StringView type_name, AssetLoaderAPI loader, AssetConfigContext context);
        void register_cooker_api(AssetTypeID type_id, StringView type_name, AssetCookerAPI cooker, AssetConfigContext context);
        void register_saver_api(AssetTypeID type_id, StringView type_name, AssetSaverAPI saver, AssetConfigContext context);

        void  purge();
        void  flush();
        void  shutdown();
        auto  get_guid(FSPath path) const -> AssetID;
        auto  get_path(AssetID guid) const -> String;
        auto  list_assets(Optional<AssetTypeID> type_filter) const -> Vector<AssetRegistryInfo>;
        void  register_asset_entry(AssetID guid, const Path& path, AssetTypeID type_id, const Vector<AssetID>& dependencies, const Path& cooked_path);
        auto  get_asset(AssetTypeID type_id, RawAssetHandle handle) -> Ref<const void>;
        auto  load_asset(AssetTypeID type_id, FSPath path) -> Result<RawAssetHandle>;
        auto  load_asset(AssetTypeID type_id, AssetID guid) -> Result<RawAssetHandle>;
        void  unload_asset(AssetTypeID type_id, RawAssetHandle handle);
        void  clone_asset(AssetTypeID type_id, RawAssetHandle handle);
        auto  save_asset(AssetTypeID type_id, const void* asset, OSPath path) -> Result<void>;
        void  reload_asset(AssetID guid);
        auto  resolve_load_path(AssetTypeID type_id, AssetID guid) -> String;
        auto  import_asset(const Path& path, bool force, Path cache_stage = {}) -> Future<Result<AssetID>>;
        void  reimport_all(bool force);
        auto  delete_asset(const Path& path) -> Result<void>;
        auto  delete_asset(AssetID guid) -> Result<void>;
        auto  move_asset(const Path& source_path, const Path& destination_path) -> Result<void>;
        auto  move_asset(AssetID guid, const Path& destination_path) -> Result<void>;
        auto  duplicate_asset(const Path& source_path, const Path& destination_path) -> Result<void>;
        void  set_watching(bool enable);
        bool  is_watching() const;
        auto  get_pipeline_stats() const -> AssetPipelineStats;
        bool  has_cooker_for(const Path& path) const;
        auto  resolve_asset_path(const Path& path) const -> std::pair<Path, Path>;
        void  poll_events();
        auto  preview(const PreviewScene& scene, JSON& metadata) -> Future<Path>;
        void  set_on_asset_reloaded(AssetReloadCallback callback);
        void  set_on_filesystem_changed(FileSystemChangeCallback callback);
        ulong get_revision() const { return revision.load(std::memory_order_acquire); }

        void handle_watch_events(const Vector<AssetWatchEvent>& events);
        void handle_watch_rename(const AssetWatchEvent& evt);

        // cooking & import helpers
        auto        find_asset_type_for_cooker(const AssetCookerAPI* cooker) const -> AssetTypeID;
        bool        is_cook_up_to_date(const Path& source_path, const Path& import_path) const;
        auto        resolve_or_create_guid(const Path& rel_path, const Path& import_path) -> AssetID;
        static JSON import_inputs(const JSON& sidecar);
        bool        execute_cooker(AssetCookerAPI* cooker, const Path& source_path, OSPath caches_path, JSON& metadata);
        static void index_cooked_asset(AssetRegistry& target, const Path& rel_path, AssetID guid, AssetTypeID type_id, const JSON& metadata, HashSet<AssetID>& current_dep_guids);
        void        commit_cooked_asset(const Path& import_path, const Path& rel_path, AssetID guid, AssetTypeID type_id, const JSON& metadata);
        auto        cook_asset_task(AssetCookerAPI* cooker, const Path& source_path, const Path& import_path, const Path& rel_path, AssetID guid, const Path& cache_stage) -> AssetID;

        // dependency helpers
        void load_dependencies(AssetID guid);
        void unload_dependencies(AssetID guid);

        // deletion helpers
        void unload_record(AssetID guid);
        void delete_metadata_and_caches(const Path& import_path, OSPath caches_path, AssetID guid);
        bool delete_directory_assets(const Path& dir_path, OSPath caches_path);
        bool delete_single_asset(const Path& full_path, const Path& rel_path, OSPath caches_path);

        // move helpers
        auto resolve_destination_path(const Path& src_full, const Path& destination) const -> std::pair<Path, Path>;
        bool move_directory_assets(const Path& src_full, const Path& src_rel, const Path& dst_full, const Path& dst_rel);
        bool move_single_asset(const Path& src_full, const Path& src_rel, const Path& dst_full, const Path& dst_rel);

        AssetServer*                              owner = nullptr;
        AMSDescriptor                             descriptor;
        mutable SharedMutex                       registry_mutex;
        AssetRegistry                             registry;
        HashMap<AssetTypeID, Own<AssetProcessor>> processors;
        HashMap<String, AssetProcessor*>          saver_extensions;
        HashMap<String, AssetProcessor*>          loader_extensions;
        HashMap<String, AssetCookerAPI*>          cooker_extensions;

        Own<AssetWatcher>        watcher;
        Atomic<bool>             shutting_down   = false;
        Atomic<ulong>            revision        = 1;
        Atomic<uint>             pending_cooks   = 0;
        Atomic<uint>             completed_cooks = 0;
        Atomic<uint>             failed_cooks    = 0;
        mutable Mutex            pipeline_mutex;
        String                   current_cooking_asset;
        Deque<AssetWatchEvent>   queued_fs_events;
        Vector<CompletedVersion> queued_completed_versions;
        AssetReloadCallback      on_asset_reloaded;
        FileSystemChangeCallback on_fs_changed;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_ASSETS_AMSSERVER_IMPL_H
