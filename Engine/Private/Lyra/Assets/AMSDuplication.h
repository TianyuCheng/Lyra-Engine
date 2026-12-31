#pragma once

#ifndef LYRA_PRIVATE_ASSETS_AMSDUPLICATION_H
#define LYRA_PRIVATE_ASSETS_AMSDUPLICATION_H

#include <Lyra/Assets/AMSServerImpl.h>

namespace lyra
{
    enum struct DuplicationPhase : uint8_t
    {
        NONE = 0,
        PLAN,
        STAGE,
        REWRITE,
        WRITE_METADATA,
        COOK,
        PUBLISH,
        VERIFY,
    };

    struct DuplicationHooks
    {
        Function<Result<void>(DuplicationPhase, const Path&)> fail_at;
    };

    struct PlannedSubAsset
    {
        String  name;
        AssetID old_guid = 0;
        AssetID new_guid = 0;
        String  old_path;
        String  new_path;
    };

    struct PlannedFileCopy
    {
        Path                    src_file;
        Path                    dst_file;
        Path                    dst_rel;
        AssetID                 old_guid    = 0;
        AssetID                 new_guid    = 0;
        AssetTypeID             type_id     = 0;
        bool                    has_import  = false;
        bool                    is_cookable = false;
        JSON                    import_meta;
        Vector<AssetID>         old_dependencies;
        Vector<PlannedSubAsset> sub_assets;
    };

    struct DuplicationPlan
    {
        Path                      src_full;
        Path                      src_rel;
        Path                      dst_full;
        Path                      dst_rel;
        bool                      is_directory = false;
        Vector<Path>              directories;
        Vector<PlannedFileCopy>   files;
        HashMap<AssetID, AssetID> guid_remap;
    };

    /**
     * @brief Explicit multi-phase transaction for duplicating single assets or asset directories.
     *
     * Phases:
     *   1. plan()               - discover entries, allocate fresh top-level and owned sub-asset GUIDs
     *   2. stage_files()        - create dirs, copy all files, rewrite typed references, write cook sidecars
     *   3. cook_and_settle()    - schedule cooks only after staging succeeds, drain ALL futures before returning
     *   4. publish_and_verify() - verify a private registry before publishing assets together
     *   5. rollback()           - run only after all async jobs settle; clean up files, caches, and registry entries
     */
    struct AssetDuplicationTransaction
    {
        explicit AssetDuplicationTransaction(AssetServer& server, DuplicationHooks hooks = {});
        explicit AssetDuplicationTransaction(AssetServer::Impl& impl, DuplicationHooks hooks = {});

        auto execute(const Path& source_path, const Path& destination_path) -> Result<void>;
        auto plan(const Path& source_path, const Path& destination_path) -> Result<void>;
        auto stage_files() -> Result<void>;
        auto cook_and_settle() -> Result<void>;
        auto publish_and_verify() -> Result<void>;
        void rollback();

        auto get_plan() const -> const DuplicationPlan& { return dup_plan; }

        static bool rewrite_typed_asset_references(const Path& file_path, const HashMap<AssetID, AssetID>& guid_remap);

    private:
        auto plan_file(const Path& s_file, const Path& d_file, const Path& d_rel, HashSet<AssetID>& allocated) -> Result<void>;
        auto infer_type_id(const Path& file_path) const -> AssetTypeID;
        auto build_copied_import_metadata(const PlannedFileCopy& item) const -> JSON;
        auto build_remapped_dependencies(const PlannedFileCopy& item) const -> Vector<AssetID>;
        auto check_hook(DuplicationPhase phase, const Path& path) -> Result<void>;

        AssetServer::Impl& impl;
        DuplicationHooks   hooks;
        DuplicationPlan    dup_plan;
        Path               cache_stage;
        Vector<Path>       promoted_files;
        Vector<Path>       created_dirs;
        auto               promote_cache() -> Result<void>;
        bool               staged = false;
    };
} // namespace lyra

#endif // LYRA_PRIVATE_ASSETS_AMSDUPLICATION_H
