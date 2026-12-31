#pragma once

#ifndef LYRA_EDITOR_PANELS_ASSET_BROWSER_VIEW_H
#define LYRA_EDITOR_PANELS_ASSET_BROWSER_VIEW_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/UISystem/Renderer/GUITypes.h>

#include "Common/SelectionModel.h"
#include <Lyra/Runtime/Application.h>

namespace lyra
{
    struct AssetServer;

    enum struct AssetBrowserDomain
    {
        App, ///< Project Assets (app://)
        Sys  ///< Engine Assets (sys://)
    };

    enum struct AssetTypeFilter : ubyte
    {
        ALL,
        SCENES,
        MODELS,
        TEXTURES,
        MATERIALS,
        SHADERS,
    };

    enum struct AssetSortMode : ubyte
    {
        NAME_ASC,
        NAME_DESC,
        TYPE_ASC,
    };

    enum struct AssetViewMode : ubyte
    {
        GRID,
        LIST,
    };

    struct AssetBrowserView
    {
    public:
        explicit AssetBrowserView(const Path& app_root, const Path& sys_root = {});
        virtual ~AssetBrowserView();

        void switch_domain(AssetBrowserDomain domain);
        void navigate_to(const Path& path, AssetBrowserDomain domain, bool record_history = true);
        bool can_go_back() const { return history_cursor > 0; }
        bool can_go_forward() const { return history_cursor + 1 < history.size(); }
        bool can_go_up() const;
        void action_navigate_back();
        void action_navigate_forward();
        void action_navigate_up();

        bool is_read_only() const { return active_domain == AssetBrowserDomain::Sys; }
        auto get_current_scheme() const -> StringView;
        auto get_app_root() const -> const Path& { return app_root; }
        auto get_sys_root() const -> const Path& { return sys_root; }
        auto get_current_dir() const -> const Path& { return curr; }
        auto get_selection() const -> const SelectionModel& { return selection; }
        auto get_selection() -> SelectionModel& { return selection; }

        // view mode, sorting & type filtering
        void set_type_filter(AssetTypeFilter filter) { type_filter = filter; }
        auto get_type_filter() const -> AssetTypeFilter { return type_filter; }
        void set_sort_mode(AssetSortMode mode) { sort_mode = mode; }
        auto get_sort_mode() const -> AssetSortMode { return sort_mode; }
        void set_view_mode(AssetViewMode mode) { view_mode = mode; }
        auto get_view_mode() const -> AssetViewMode { return view_mode; }

        // file operations (usable from UI, shortcuts, and tests)
        bool action_import_file();
        bool action_duplicate_selected();
        bool action_copy_selected();
        bool action_paste_into_current();
        void action_select_all();
        bool move_asset_to_directory(StringView src_vpath_or_path, const Path& target_dir);
        bool action_create_material(StringView name);
        bool action_create_pipeline(StringView name);
        void action_reveal_in_os(const Path& path) const;
        void action_open_external(const Path& path) const;

        // asset selection, locate & thumbnail queries
        auto  get_selected_asset_path() const -> Optional<Path>;
        auto  get_selected_asset_vpath() const -> String;
        ulong get_selection_version() const { return selection_version; }
        bool  select_asset_file(const Path& file_path);
        bool  locate_asset(StringView vpath_or_rel);
        auto  get_asset_thumbnail(StringView vpath) const -> std::pair<GUITextureHandle, Vector2>;

        bool did_consume_delete_key() const { return did_consume_command("edit.delete"); }
        bool did_consume_command(StringView command_id) const { return consumed_commands.contains(String(command_id)); }

        void bind(Application& app);

        void update(AppContext& context);

    private:
        // ui helpers
        void show_header_toolbar();
        void show_sidebar_tree();
        void show_tree_root(CString label, CString icon, const Path& root_path, AssetBrowserDomain domain);
        void show_directory_node(const Path& dir_path, const Path& domain_root, AssetBrowserDomain domain);
        void show_breadcrumb();
        void show_dir_files(AppContext& context);
        void show_item(AppContext& context, StringView name, bool is_folder);
        void show_context_menu(AppContext& context);
        void show_create_menu();
        void show_status_bar(AppContext& context);
        void show_modals(AppContext& context);

        // modals
        void show_new_scene_dialog();
        void show_new_material_dialog();
        void show_new_pipeline_dialog();
        void show_new_file_dialog();
        void show_new_folder_dialog();
        void show_rename_dialog();
        void show_delete_dialog(AppContext& context);
        void show_import_indicator();
        void show_input_modal(CString title, bool* p_open, CString prompt, char* buffer, usize buffer_size, CString action_label, FunctionRef<void(StringView)> on_submit);
        void handle_panel_shortcuts();
        void attach_folder_drop_targets(const Path& target_dir);

        // actions
        void action_create_scene(StringView name);
        void action_delete_selected();
        void action_rename(StringView old_name, StringView new_name);
        void action_create_folder(StringView name);
        void action_create_file(StringView name);
        void action_reimport_selected(AssetServer* ams);

    private:
        // data helpers
        void update_directory(const Path& path, bool force = false);
        void perform_update_directory(const Path& path, bool force = false);
        void handle_file_drop(AppContext& context);

        auto get_gui_renderer() const -> GUIRenderer*;
        auto get_asset_server() const -> AssetServer*;

        auto get_thumbnail(AppContext& context, StringView name) -> std::pair<GUITextureHandle, Vector2>;
        void load_thumbnails(AppContext& context);
        void load_editor_icons();

    private:
        struct Breadcrumb
        {
            String name;
            Path   path;
        };

        struct HistoryEntry
        {
            Path               path;
            AssetBrowserDomain domain;
        };

        struct ThumbnailTexture
        {
            GPUTexture texture;
            GUITexture gui_texture;
            bool       valid = false;
        };

        struct TextureUploadEntry
        {
            String   name;
            int      width  = 0;
            int      height = 0;
            uint8_t* pixels = nullptr;
        };

        static auto upload_rgba_textures(Vector<TextureUploadEntry>& entries, GUIRenderer* gui)
            -> Vector<std::pair<String, ThumbnailTexture>>;
        static auto create_texture_from_memory(const void* data, usize size, GUIRenderer* gui) -> ThumbnailTexture;

    private:
        AssetBrowserDomain active_domain = AssetBrowserDomain::App;
        Path               app_root;
        Path               sys_root;
        Path               root;
        Path               curr;
        AppContext*        context = nullptr;
        AssetServer*       ams     = nullptr;

        Vector<String>     files                   = {};
        Vector<String>     folders                 = {};
        Vector<String>     all_items               = {}; // cached combined list
        Vector<Breadcrumb> breadcrumbs             = {};
        uint               session_success         = 0;
        uint               session_failure         = 0;
        uint               session_start_completed = 0;
        uint               session_start_failed    = 0;
        uint               last_completed_cooks    = 0;
        bool               was_cooking             = false;
        bool               needs_tree_reveal       = true;
        float              notification_timer      = 0.0f;

        SelectionModel selection;
        ulong          selection_version    = 0;
        bool           is_marquee_selecting = false;
        Vector2        marquee_start_pos    = {0.0f, 0.0f};
        Vector<String> initial_selection    = {};

        ThumbnailTexture                  folder_icon;
        ThumbnailTexture                  file_icon;
        HashMap<String, ThumbnailTexture> thumbnails;
        Vector<std::pair<String, String>> queued_thumbnails;

        bool show_new_scene_modal    = false;
        bool show_new_material_modal = false;
        bool show_new_pipeline_modal = false;
        bool show_new_file_modal     = false;
        bool show_new_folder_modal   = false;
        bool show_delete_modal       = false;
        bool show_rename_modal       = false;

        bool open_new_scene_modal    = false;
        bool open_new_material_modal = false;
        bool open_new_pipeline_modal = false;
        bool open_new_file_modal     = false;
        bool open_new_folder_modal   = false;
        bool open_delete_modal       = false;
        bool open_rename_modal       = false;

        char new_scene_name[256]    = "NewScene";
        char new_material_name[256] = "NewMaterial";
        char new_pipeline_name[256] = "NewPipeline";
        char new_file_name[256]     = "";
        char new_folder_name[256]   = "";
        char rename_buffer[256]     = "";
        char search_filter[256]     = "";

        AssetTypeFilter type_filter     = AssetTypeFilter::ALL;
        AssetSortMode   sort_mode       = AssetSortMode::NAME_ASC;
        AssetViewMode   view_mode       = AssetViewMode::GRID;
        Vector<Path>    clipboard_paths = {};
        float           icon_size       = 128.0f;

        // sidebar and history state
        bool  show_sidebar  = true;
        float sidebar_width = 0.0f;

        static constexpr usize MAX_HISTORY    = 64;
        Vector<HistoryEntry>   history        = {};
        usize                  history_cursor = 0;

        Path            next_path;
        bool            needs_refresh     = false;
        bool            force_refresh     = false;
        HashSet<String> consumed_commands = {};
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_ASSET_BROWSER_VIEW_H
