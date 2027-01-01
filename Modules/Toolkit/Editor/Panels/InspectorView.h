#pragma once

#ifndef LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
#define LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Scene/SceneNode.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/Scripting/ScriptTypes.h>

#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/PipelineAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

#include "Common/EditorTruth.h"
#include "Common/EditorAssetSlot.h"
#include "Common/AssetDocumentManager.h"
#include "Common/ComponentEditSession.h"

namespace lyra
{
    struct InspectorView
    {
    public:
        InspectorView(AssetDocumentManager& documents, ComponentEditSession& edits) : edit_session(edits), asset_docs(documents) {}

        // lifecycle
        void bind(Application& app);
        void update(AppContext& context);

        // inspector lock (pin) controls
        void set_locked(AppContext& context, bool lock);
        void set_locked(bool lock);
        bool is_locked() const { return locked; }
        auto get_inspected_entities(AppContext& context) const -> Vector<Entity>;

        // component authoring actions (undoable via EditorTruth + marks SceneManager dirty)
        bool add_component(AppContext& context, SceneNode node, StringView type_name);
        bool remove_component(AppContext& context, SceneNode node, StringView type_name);
        bool reset_component(AppContext& context, SceneNode node, StringView type_name);
        bool set_component_disabled(AppContext& context, SceneNode node, StringView type_name, bool disabled);

        // multi-entity batch inspection & editing (single-transaction undo via EditorTruth)
        auto collect_common_components(const World& world, const ScriptLayer& scripting, View<Entity> targets) const -> Vector<const ComponentDescriptor*>;
        bool batch_set_position(AppContext& context, View<Entity> targets, const Vector3& position, uint8_t axis_mask = 0x7, bool continuous = false);
        bool batch_set_rotation_euler(AppContext& context, View<Entity> targets, const Vector3& euler_deg, uint8_t axis_mask = 0x7, bool continuous = false);
        bool batch_set_scale(AppContext& context, View<Entity> targets, const Vector3& scale, uint8_t axis_mask = 0x7, bool continuous = false);
        bool batch_add_component(AppContext& context, View<Entity> targets, StringView type_name);
        bool batch_remove_component(AppContext& context, View<Entity> targets, StringView type_name);
        bool batch_reset_component(AppContext& context, View<Entity> targets, StringView type_name);
        bool batch_set_component_disabled(AppContext& context, View<Entity> targets, StringView type_name, bool disabled);
        bool batch_copy_component_fields(AppContext& context, View<Entity> targets, StringView type_name, View<uint> field_indices);
        auto find_component_field_index(const ComponentDescriptor& desc, StringView field_name) const -> Optional<uint>;

        // component value clipboard
        bool copy_component(AppContext& context, SceneNode node, StringView type_name);
        bool paste_component(AppContext& context, SceneNode node, StringView type_name);
        bool has_copied_component(StringView type_name) const;

        // asset inspector mode & live material editing (backed by AssetDocumentManager)
        bool  inspect_asset(AppContext& context, const Path& file_path, StringView vpath = "");
        void  clear_inspected_asset();
        bool  is_inspecting_asset() const { return asset_docs.is_open(); }
        auto  get_inspected_asset_kind() const -> InspectedAssetKind { return asset_docs.active().kind; }
        auto  get_inspected_asset_path() const -> const Path& { return asset_docs.active().file_path; }
        bool  is_inspected_asset_dirty() const { return asset_docs.is_active_dirty(); }
        bool  has_dirty_assets() const;
        usize dirty_asset_count() const;
        bool  save_all_dirty_assets(AppContext& context);
        void  discard_all_dirty_assets(AppContext& context);

        bool set_inspected_material_param(AppContext& context, StringView key, const MaterialParamValue& value);
        bool set_inspected_material_texture(AppContext& context, StringView key, TextureAssetHandle texture);
        bool save_inspected_asset(AppContext& context);
        bool revert_inspected_asset(AppContext& context);

        auto get_inspected_material() const -> const MaterialAsset*;
        auto get_inspected_matshader() const -> const MaterialShaderAsset*;
        auto get_inspected_pipeline() const -> const PipelineAsset*;
        auto get_asset_picker() -> EditorAssetPickerState& { return asset_picker; }
        auto get_document_manager() -> AssetDocumentManager& { return asset_docs; }
        auto get_document_manager() const -> const AssetDocumentManager& { return asset_docs; }
        auto get_edit_session() -> ComponentEditSession& { return edit_session; }

    private:
        struct ComponentClipboard
        {
            String        type_name;
            ComponentData data;
            bool          disabled = false;
        };

        void draw_lock_button(AppContext& context);
        void draw_inspector(AppContext& context, World& world, SceneNode node);
        void draw_multi_inspector(AppContext& context, World& world, View<Entity> targets);
        void draw_add_component_picker(AppContext& context, World& world, ScriptLayer& scripting, View<Entity> targets);
        void flush_pending_edit(AppContext& context, World& world);

        void draw_asset_inspector(AppContext& context);
        void draw_material_inspector(AppContext& context);
        void draw_matshader_inspector(AppContext& context);
        void draw_pipeline_inspector(AppContext& context);
        void draw_import_metadata_section(AppContext& context, bool standalone);
        void sync_material_to_render_world(AppContext& context);
        bool save_import_metadata(AppContext& context, bool trigger_reimport);
        void sync_active_dirty_doc();

        ComponentEditSession&  edit_session;
        ComponentClipboard     component_clipboard;
        EditorAssetPickerState asset_picker;
        AssetDocumentManager&  asset_docs;
        bool                   locked                       = false;
        bool                   locked_on_asset              = false;
        Vector<Entity>         locked_entities              = {};
        Vector<Entity>         last_seen_entities           = {};
        Entity                 last_selected_entity         = entt::null;
        usize                  last_selection_count         = 0;
        ulong                  last_asset_selection_version = 0;
        bool                   open_add_component_modal     = false;
        bool                   show_add_component_modal     = false;
        char                   component_search[128]        = "";
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_INSPECTOR_VIEW_H
