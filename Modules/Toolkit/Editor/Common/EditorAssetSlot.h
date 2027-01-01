#pragma once

#ifndef LYRA_EDITOR_COMMON_EDITOR_ASSET_SLOT_H
#define LYRA_EDITOR_COMMON_EDITOR_ASSET_SLOT_H

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/UUID.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Promise.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct AppContext;

    /**
     * @brief Single entry displayed inside the searchable asset reference picker modal.
     */
    struct AssetPickerEntry
    {
        GUID   guid = 0;
        UUID   type = {};
        String display_name;
        String vpath;
        bool   is_builtin = false;
    };

    /**
     * @brief Per-panel state and cached typed asset index for the searchable asset reference picker modal (S1).
     */
    struct EditorAssetPickerState
    {
    public:
        void open_for_slot(StringView slot_key, StringView label, GUID current_guid, UUID type_id, StringView type_name);
        void submit_result(GUID picked_guid);
        bool consume_result(StringView slot_key, GUID& in_out_guid);
        void close();

        bool is_open() const { return show_modal; }
        auto get_active_slot_key() const -> StringView { return active_slot_key; }

        // cached typed asset index (invalidated by AssetServer revision or root changes, S1)
        auto get_compatible_assets(AppContext& context, UUID type_id = {}) -> const Vector<AssetPickerEntry>&;
        void invalidate_cache();
        // Poll once per frame. A null result means the worker is still indexing.
        auto  poll_assets(AppContext& context, UUID type_id) -> const Vector<AssetPickerEntry>*;
        ulong get_disk_scan_count() const { return disk_scan_count; }
        void  reset_disk_scan_count() { disk_scan_count = 0; }

        bool                                    open_modal          = false;
        bool                                    show_modal          = false;
        String                                  active_slot_key     = {};
        String                                  modal_label         = {};
        UUID                                    filter_type         = {};
        String                                  filter_type_name    = {};
        GUID                                    current_guid        = 0;
        bool                                    has_pending_result  = false;
        String                                  pending_slot_key    = {};
        GUID                                    pending_guid        = 0;
        char                                    search_buf[128]     = "";
        HashMap<UUID, Vector<AssetPickerEntry>> cached_entries      = {};
        ulong                                   cached_ams_revision = 0;
        Path                                    cached_app_root     = {};
        Path                                    cached_sys_root     = {};
        ulong                                   disk_scan_count     = 0;

    private:
        void                             refresh_revision(AppContext& context);
        Future<Vector<AssetPickerEntry>> pending;
        UUID                             pending_type       = {};
        ulong                            generation         = 0;
        ulong                            pending_generation = 0;
    };

    // --- asset reference resolution & picker helpers ---

    String                   format_asset_display_name(AppContext& context, GUID guid, UUID type_id = {});
    Vector<AssetPickerEntry> collect_compatible_assets(AppContext& context, UUID type_id = {});
    Optional<GUID>           resolve_asset_guid_for_type(AppContext& context, StringView vpath, UUID expected_type = {});

    // --- editor asset slot widget & modal ---

    bool draw_asset_slot(
        AppContext&             context,
        EditorAssetPickerState& picker,
        StringView              slot_key,
        CString                 label,
        GUID&                   in_out_guid,
        UUID                    type_id   = {},
        CString                 type_name = nullptr);

    void render_asset_picker_modal(AppContext& context, EditorAssetPickerState& picker);

} // namespace lyra

#endif // LYRA_EDITOR_COMMON_EDITOR_ASSET_SLOT_H
