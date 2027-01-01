#pragma once

#ifndef LYRA_EDITOR_COMMON_ASSET_DOCUMENT_MANAGER_H
#define LYRA_EDITOR_COMMON_ASSET_DOCUMENT_MANAGER_H

#include <Lyra/Runtime/Application.h>

#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/PipelineAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    enum struct InspectedAssetKind : uint8_t
    {
        NONE = 0,
        MATERIAL,
        MATERIAL_SHADER,
        PIPELINE,
        IMPORT_META,
        GENERIC,
    };

    struct AssetDocumentState
    {
        InspectedAssetKind       kind              = InspectedAssetKind::NONE;
        Path                     file_path         = {};
        String                   vpath             = {};
        AssetID                  guid              = 0;
        bool                     has_managed_guid  = false;
        bool                     read_only         = false;
        bool                     dirty             = false;
        MaterialAsset            material          = {};
        MaterialAsset            baseline_material = {};
        MaterialShaderAsset      matshader         = {};
        MaterialValidationResult validation        = {};
        PipelineAsset            pipeline          = {};
        Path                     import_path       = {};
        JSON                     baseline_import   = {};
        JSON                     import_json       = {};
        bool                     has_import        = false;
        bool                     import_dirty      = false;
        String                   status_notice     = {};
    };

    /**
     * @brief Owns open/dirty asset documents, GUID+kind identity across moves/renames,
     *        current-path resolution on every save, and live RenderWorld preview rollback (M2, D2).
     */
    struct AssetDocumentManager
    {
    public:
        bool open(AppContext& context, const Path& file_path, StringView vpath = "");
        void clear_active();
        bool resume_dirty(AppContext& context);

        bool is_open() const { return active_doc.kind != InspectedAssetKind::NONE; }
        auto active() -> AssetDocumentState& { return active_doc; }
        auto active() const -> const AssetDocumentState& { return active_doc; }

        bool  is_active_dirty() const { return active_doc.dirty || active_doc.import_dirty; }
        bool  has_dirty() const;
        usize dirty_count() const;

        bool set_material_param(AppContext& context, StringView key, const MaterialParamValue& value);
        bool set_material_texture(AppContext& context, StringView key, TextureAssetHandle texture);
        bool set_import_metadata_field(StringView key, const JSON& value);

        bool save_active(AppContext& context);
        bool save_import_metadata(AppContext& context, bool trigger_reimport);
        bool revert_active(AppContext& context);
        bool save_all_dirty(AppContext& context);
        void discard_all_dirty(AppContext& context);

        void sync_active_dirty_doc();
        void sync_material_to_render_world(AppContext& context);
        void resolve_current_paths(AppContext& context, AssetDocumentState& doc) const;

        static auto make_doc_key(InspectedAssetKind kind, AssetID guid, bool has_managed_guid, const Path& file_path) -> String;

    private:
        bool save_source(AppContext& context);
        void stash_active_if_needed();

        AssetDocumentState                  active_doc;
        HashMap<String, AssetDocumentState> dirty_docs;
    };
} // namespace lyra

#endif // LYRA_EDITOR_COMMON_ASSET_DOCUMENT_MANAGER_H
