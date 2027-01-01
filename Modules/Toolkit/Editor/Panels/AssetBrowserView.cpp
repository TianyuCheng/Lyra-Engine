#include <fstream>
#include <stb_image.h>
#include <cmrc/cmrc.hpp>
#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/UISystem.hpp>
#include <absl/strings/ascii.h>
#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Logger.h>

// local imports
#include "AssetBrowserView.h"
#include <Lyra/FileSystem.hpp>
#include "Common/EditorActions.h"
#include "Common/EditorCommands.h"

CMRC_DECLARE(editor);

#define LYRA_FILES_WINDOW_NAME (LYRA_ICON_FOLDER " Files")

using namespace lyra;

static CString type_filter_label(AssetTypeFilter filter)
{
    switch (filter) {
        case AssetTypeFilter::SCENES:
            return "Scenes";
        case AssetTypeFilter::MODELS:
            return "Models";
        case AssetTypeFilter::TEXTURES:
            return "Textures";
        case AssetTypeFilter::MATERIALS:
            return "Materials";
        case AssetTypeFilter::SHADERS:
            return "Shaders";
        case AssetTypeFilter::ALL:
        default:
            return "All Types";
    }
}

static CString sort_mode_label(AssetSortMode mode)
{
    switch (mode) {
        case AssetSortMode::NAME_DESC:
            return "Z-A";
        case AssetSortMode::TYPE_ASC:
            return "Type";
        case AssetSortMode::NAME_ASC:
        default:
            return "A-Z";
    }
}

static bool matches_type_filter(StringView filename, AssetTypeFilter filter)
{
    if (filter == AssetTypeFilter::ALL) {
        return true;
    }

    String ext = absl::AsciiStrToLower(Path(filename).extension().string());
    switch (filter) {
        case AssetTypeFilter::SCENES:
            return ext == ".scene";
        case AssetTypeFilter::MODELS:
            return ext == ".model" || ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".stl" || ext == ".mesh";
        case AssetTypeFilter::TEXTURES:
            return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" ||
                   ext == ".hdr" || ext == ".exr" || ext == ".ktx" || ext == ".ktx2" || ext == ".tex";
        case AssetTypeFilter::MATERIALS:
            return ext == ".mat" || ext == ".material" || ext == ".matshader" || ext == ".pipeline";
        case AssetTypeFilter::SHADERS:
            return ext == ".slang" || ext == ".matshader" || ext == ".shader" || ext == ".pipeline";
        case AssetTypeFilter::ALL:
        default:
            return true;
    }
}

static Path resolve_unique_copy_path(const Path& dir, const Path& src_path, StringView suffix = "_Copy")
{
    std::error_code ec;
    String          stem = src_path.stem().string();
    String          ext  = fs::is_directory(src_path, ec) ? String() : src_path.extension().string();

    Path candidate = dir / (stem + String(suffix) + ext);
    if (!fs::exists(candidate, ec)) {
        return candidate;
    }

    for (int i = 2; i < 1000; ++i) {
        candidate = dir / (stem + String(suffix) + " " + std::to_string(i) + ext);
        if (!fs::exists(candidate, ec)) {
            return candidate;
        }
    }
    return candidate;
}

static Path resolve_unique_import_path(const Path& dir, const Path& filename)
{
    std::error_code ec;
    Path            candidate = dir / filename;
    if (!fs::exists(candidate, ec)) {
        return candidate;
    }

    String stem = filename.stem().string();
    String ext  = filename.extension().string();
    for (int i = 1; i < 1000; ++i) {
        candidate = dir / (stem + "_" + std::to_string(i) + ext);
        if (!fs::exists(candidate, ec)) {
            return candidate;
        }
    }
    return candidate;
}

static bool is_same_or_descendant(const Path& ancestor, const Path& candidate)
{
    std::error_code ec;
    Path            a = fs::weakly_canonical(ancestor, ec);
    Path            c = fs::weakly_canonical(candidate, ec);
    if (a == c) {
        return true;
    }
    Path rel = fs::relative(c, a, ec);
    return !ec && !rel.empty() && *rel.begin() != "..";
}

static String quote_shell_arg(const Path& path)
{
    String s = path.string();
    String out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (char c : s) {
        if (c == '"' || c == '\\') {
            out.push_back('\\');
        }
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

AssetBrowserView::AssetBrowserView(const Path& app_root, const Path& sys_root)
    : active_domain(AssetBrowserDomain::App), app_root(app_root), sys_root(sys_root), root(app_root), curr(app_root)
{
    assert(fs::exists(app_root));
    assert(fs::is_directory(app_root));

    history.push_back({app_root, AssetBrowserDomain::App});
    history_cursor = 0;
}

void AssetBrowserView::switch_domain(AssetBrowserDomain domain)
{
    if (active_domain == domain) return;
    const auto& new_root = (domain == AssetBrowserDomain::Sys) ? sys_root : app_root;
    navigate_to(new_root, domain, true);
}

void AssetBrowserView::navigate_to(const Path& path, AssetBrowserDomain domain, bool record_history)
{
    if (record_history) {
        if (history.empty() || history[history_cursor].path != path || history[history_cursor].domain != domain) {
            if (history_cursor + 1 < history.size()) {
                history.erase(history.begin() + history_cursor + 1, history.end());
            }
            history.push_back({path, domain});
            if (history.size() > MAX_HISTORY) {
                history.erase(history.begin());
            }
            history_cursor = history.size() - 1;
        }
    }

    if (active_domain != domain) {
        active_domain = domain;
        root          = (active_domain == AssetBrowserDomain::Sys) ? sys_root : app_root;
    }
    needs_tree_reveal = true;
    update_directory(path);
}

void AssetBrowserView::action_navigate_back()
{
    if (can_go_back()) {
        --history_cursor;
        const auto& entry = history[history_cursor];
        navigate_to(entry.path, entry.domain, false);
    }
}

void AssetBrowserView::action_navigate_forward()
{
    if (can_go_forward()) {
        ++history_cursor;
        const auto& entry = history[history_cursor];
        navigate_to(entry.path, entry.domain, false);
    }
}

StringView AssetBrowserView::get_current_scheme() const
{
    return (active_domain == AssetBrowserDomain::Sys) ? vfs::SchemeSys : vfs::SchemeApp;
}

Optional<Path> AssetBrowserView::get_selected_asset_path() const
{
    if (selection.size() != 1) {
        return std::nullopt;
    }

    Path            candidate = curr / selection.items[0];
    std::error_code ec;
    if (fs::exists(candidate, ec) && fs::is_regular_file(candidate, ec)) {
        return candidate;
    }
    return std::nullopt;
}

String AssetBrowserView::get_selected_asset_vpath() const
{
    auto selected = get_selected_asset_path();
    if (!selected) {
        return {};
    }

    std::error_code ec;
    Path            rel = fs::relative(*selected, root, ec);
    String          sub = (!ec && !rel.empty() && *rel.begin() != "..")
                              ? rel.generic_string()
                              : selected->filename().generic_string();
    return VFSPath(get_current_scheme(), sub).to_string();
}

bool AssetBrowserView::select_asset_file(const Path& file_path)
{
    std::error_code ec;
    if (file_path.empty() || !fs::exists(file_path, ec) || !fs::is_regular_file(file_path, ec)) {
        return false;
    }

    AssetBrowserDomain target_domain = active_domain;
    Path               rel_app       = fs::relative(file_path, app_root, ec);
    if (!ec && !rel_app.empty() && *rel_app.begin() != "..") {
        target_domain = AssetBrowserDomain::App;
    } else if (!sys_root.empty()) {
        ec.clear();
        Path rel_sys = fs::relative(file_path, sys_root, ec);
        if (!ec && !rel_sys.empty() && *rel_sys.begin() != "..") {
            target_domain = AssetBrowserDomain::Sys;
        }
    }

    Path parent_dir = file_path.parent_path();
    navigate_to(parent_dir, target_domain, true);
    perform_update_directory(parent_dir, true);
    selection.select_only(file_path.filename().string());
    ++selection_version;
    return true;
}

bool AssetBrowserView::locate_asset(StringView vpath_or_rel)
{
    if (vpath_or_rel.empty()) {
        return false;
    }

    VFSPath            vp = VFSPath::parse(vpath_or_rel);
    Path               target_path;
    AssetBrowserDomain target_domain = AssetBrowserDomain::App;

    if (vp.is_valid()) {
        if (vp.scheme == vfs::SchemeSys && !sys_root.empty()) {
            target_domain = AssetBrowserDomain::Sys;
            target_path   = sys_root / Path(vp.path);
        } else {
            target_domain = AssetBrowserDomain::App;
            target_path   = app_root / Path(vp.path);
        }
    } else {
        Path raw(vpath_or_rel);
        if (raw.is_absolute()) {
            return select_asset_file(raw);
        }
        target_path = app_root / raw;
    }

    std::error_code ec;
    if (!fs::exists(target_path, ec) || !fs::is_regular_file(target_path, ec)) {
        return false;
    }

    Path parent_dir = target_path.parent_path();
    navigate_to(parent_dir, target_domain, true);
    perform_update_directory(parent_dir, true);
    selection.select_only(target_path.filename().string());
    ++selection_version;
    return true;
}

std::pair<GUITextureHandle, Vector2> AssetBrowserView::get_asset_thumbnail(StringView vpath) const
{
    if (vpath.empty()) {
        return {GUITextureHandle{}, Vector2(0.0f, 0.0f)};
    }

    VFSPath vp   = VFSPath::parse(vpath);
    Path    p    = vp.is_valid() ? Path(vp.path) : Path(vpath);
    String  name = p.filename().string();
    auto    it   = thumbnails.find(name);
    if (it != thumbnails.end() && it->second.valid) {
        return {it->second.gui_texture.texid,
            Vector2(static_cast<float>(it->second.texture.width), static_cast<float>(it->second.texture.height))};
    }
    return {GUITextureHandle{}, Vector2(0.0f, 0.0f)};
}

AssetBrowserView::~AssetBrowserView()
{
    if (ams) ams->set_on_filesystem_changed({});
    if (auto gui = get_gui_renderer()) {
        if (folder_icon.valid) {
            gui->delete_texture(folder_icon.gui_texture);
            folder_icon.valid = false;
        }
        if (file_icon.valid) {
            gui->delete_texture(file_icon.gui_texture);
            file_icon.valid = false;
        }
        for (auto& [name, thumb] : thumbnails) {
            if (thumb.valid) {
                gui->delete_texture(thumb.gui_texture);
            }
        }
    }
    thumbnails.clear();
}

GUIRenderer* AssetBrowserView::get_gui_renderer() const
{
    return (context && context->services.has<GUIRenderer*>()) ? context->services.get<GUIRenderer*>() : nullptr;
}

AssetServer* AssetBrowserView::get_asset_server() const
{
    return ams;
}

void AssetBrowserView::bind(Application& app)
{
    context = &app.get_context();
    app.get_services().add<AssetBrowserView*>(this);
    ams = context->services.try_get<AssetServer*>();
    assert(ams != nullptr && "AssetBrowserView requires AssetServer to be present in services");

    last_completed_cooks = ams->get_pipeline_stats().completed_count;
    ams->set_on_filesystem_changed([this]() {
        needs_refresh = true;
        force_refresh = true;
    });
    app.bind<AppEvent::UPDATE, &AssetBrowserView::update>(*this);
    update_directory(root, true);
    load_editor_icons();
}

void AssetBrowserView::update(AppContext& context)
{

    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_assets : nullptr;
    if (p_open && !*p_open) {
        return;
    }

    if ((!folder_icon.valid || !file_icon.valid) && get_gui_renderer()) {
        load_editor_icons();
    }

    if (auto ams = get_asset_server()) {
        auto stats = ams->get_pipeline_stats();
        if (stats.completed_count != last_completed_cooks) {
            last_completed_cooks = stats.completed_count;
            // invalidate failed/pending thumbnail cache entries so newly generated .import thumbnails load automatically
            for (auto it = thumbnails.begin(); it != thumbnails.end();) {
                if (!it->second.valid) {
                    thumbnails.erase(it++);
                } else {
                    ++it;
                }
            }
        }
    }

    if (needs_refresh) {
        perform_update_directory(next_path, force_refresh);
        needs_refresh = false;
        force_refresh = false;
    }

    ui::workspace::dock_default(LYRA_FILES_WINDOW_NAME, ui::Area::Bottom);

    if (sidebar_width <= 0.0f) {
        // calculate tree row width required by the root items dynamically:
        // arrow (font_size + padding) + icon + spacing + label text + frame padding
        const float font_size  = ui::get_font_size();
        const float char_width = ui::get_char_width();

        auto calc_root_item_width = [&](CString label, CString icon) -> float {
            float width = 0.0f;
            // arrow and indentation
            width += font_size + 4.0f;
            // icon glyph and following spacing
            if (icon && *icon != '\0') {
                width += ui::calc_text_size(icon).x + ui::calc_text_size("  ").x;
            }
            // label text
            if (label && *label != '\0') {
                width += ui::calc_text_size(label).x;
            }
            // item frame padding (left & right)
            width += 8.0f;
            return width;
        };

        float sys_w          = calc_root_item_width("Engine (sys://)", LYRA_ICON_SYSTEM);
        float app_w          = calc_root_item_width("Project (app://)", LYRA_ICON_HOME);
        float max_root_width = std::max(sys_w, app_w);

        // container window padding (left & right) + vertical scrollbar allowance
        float container_overhead = 32.0f;

        // additional breathing room (~8 characters of margin so child hierarchy has room to expand)
        float additional_margin = char_width * 8.0f + 32.0f;

        sidebar_width = max_root_width + container_overhead + additional_margin;
    }

    ui::panel(LYRA_FILES_WINDOW_NAME, p_open, ui::PanelFlag::NoScroll, [&]() {
        handle_file_drop(context);

        // Route shortcuts to the focused panel, including its child windows.
        handle_panel_shortcuts();

        show_header_toolbar();
        ui::separator();

        auto render_file_browser = [&]() {
            show_dir_files(context);
            show_context_menu(context);
            show_modals(context);
        };

        constexpr float reserve_bottom = 44.0f;
        if (show_sidebar) {
            ui::split_pane("##AssetBrowserSplitter", sidebar_width, [&]() {
                show_sidebar_tree();
            },
                render_file_browser, 160.0f, 200.0f, reserve_bottom);
        } else {
            ui::scroll_area("FileBrowser", reserve_bottom, render_file_browser);
        }

        ui::separator();
        show_status_bar(context);
    });
}

// --- UI Helpers ---

void AssetBrowserView::show_header_toolbar()
{
    ui::toolbar([&]() {
        // 1. Toggle Sidebar Button
        ui::icon_button(
            LYRA_ICON_TREE,
            [&]() {
                show_sidebar = !show_sidebar;
            },
            show_sidebar ? "Hide folder tree" : "Show folder tree",
            show_sidebar ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);

        ui::space(4.0f);

        // 2. Navigation Back & Forward Buttons
        ui::icon_button(
            LYRA_ICON_NAV_BACK,
            [&]() {
                action_navigate_back();
            },
            can_go_back() ? "Back (Alt+Left)" : nullptr,
            can_go_back(),
            ui::ButtonRole::Ghost);

        ui::space(2.0f);

        ui::icon_button(
            LYRA_ICON_NAV_FORWARD,
            [&]() {
                action_navigate_forward();
            },
            can_go_forward() ? "Forward (Alt+Right)" : nullptr,
            can_go_forward(),
            ui::ButtonRole::Ghost);

        ui::space(2.0f);

        ui::icon_button(
            LYRA_ICON_HOME,
            [&]() {
                action_navigate_up();
            },
            can_go_up() ? "Parent Folder (Alt+Up)" : nullptr,
            can_go_up(),
            ui::ButtonRole::Ghost);

        ui::space(6.0f);
        ui::separator();
        ui::space(6.0f);

        // 3. Breadcrumbs (Unified hierarchy starting from domain root)
        show_breadcrumb();

        ui::spacer();

        // 4. Filter, Sort & View Mode controls
        String filter_btn = String(LYRA_ICON_FILTER) + " " + type_filter_label(type_filter);
        ui::button(filter_btn.c_str(), [&]() {
            uint next   = (static_cast<uint>(type_filter) + 1u) % 6u;
            type_filter = static_cast<AssetTypeFilter>(next);
        },
            type_filter != AssetTypeFilter::ALL ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);
        ui::tooltip("Filter by Asset Type (Click to cycle, Right-Click to pick)");
        ui::item_context_menu([&]() {
            constexpr AssetTypeFilter filters[] = {
                AssetTypeFilter::ALL,
                AssetTypeFilter::SCENES,
                AssetTypeFilter::MODELS,
                AssetTypeFilter::TEXTURES,
                AssetTypeFilter::MATERIALS,
                AssetTypeFilter::SHADERS,
            };
            for (auto f : filters) {
                ui::menu_check_item(type_filter_label(f), type_filter == f, [&, f](const bool&) {
                    type_filter = f;
                });
            }
        });

        ui::button(sort_mode_label(sort_mode), [&]() {
            uint next = (static_cast<uint>(sort_mode) + 1u) % 3u;
            sort_mode = static_cast<AssetSortMode>(next);
        },
            ui::ButtonRole::Ghost);
        ui::tooltip("Sort Order (A-Z / Z-A / Type)");

        ui::button(view_mode == AssetViewMode::GRID ? "Grid" : "List", [&]() {
            view_mode = (view_mode == AssetViewMode::GRID) ? AssetViewMode::LIST : AssetViewMode::GRID;
        },
            ui::ButtonRole::Ghost);
        ui::tooltip("Toggle Grid / List View");

        ui::separator();

        // 5. Actions (Import, Refresh, New Folder)
        if (!is_read_only()) {
            ui::icon_button(LYRA_ICON_IMPORT, [&]() {
                (void)action_import_file();
            },
                "Import file into current folder", ui::ButtonRole::Ghost);
        }

        ui::icon_button(LYRA_ICON_REFRESH, [&]() {
            update_directory(curr, true);
        },
            "Refresh directory", ui::ButtonRole::Ghost);

        if (!is_read_only()) {
            ui::icon_button(LYRA_ICON_NEW_FOLDER, [&]() {
                show_new_folder_modal = true;
                open_new_folder_modal = true;
            },
                "Create new folder", ui::ButtonRole::Ghost);
        }

        ui::separator();
        ui::search_bar(search_filter, sizeof(search_filter), 200.0f, "Search...");
    });
}

void AssetBrowserView::show_sidebar_tree()
{
    // 1. engine root node (sys://)
    if (!sys_root.empty() && fs::exists(sys_root)) {
        show_tree_root("Engine (sys://)", LYRA_ICON_SYSTEM, sys_root, AssetBrowserDomain::Sys);
    }

    // 2. project root node (app://)
    if (!app_root.empty() && fs::exists(app_root)) {
        show_tree_root("Project (app://)", LYRA_ICON_HOME, app_root, AssetBrowserDomain::App);
    }

    // consume one-shot tree reveal request once rendered
    needs_tree_reveal = false;
}

void AssetBrowserView::show_tree_root(CString label, CString icon, const Path& root_path, AssetBrowserDomain domain)
{
    bool is_selected = (active_domain == domain && curr == root_path);

    // auto-open root if current directory belongs to this domain
    std::error_code ec;
    auto            rel         = fs::relative(curr, root_path, ec);
    bool            is_ancestor = (!ec && !rel.empty() && *rel.begin() != "..");

    ui::TreeItemDescriptor desc;
    desc.id          = std::hash<String>{}(to_string(root_path));
    desc.label       = label;
    desc.icon        = icon;
    desc.is_selected = is_selected;
    desc.flags |= ui::TreeNodeFlag::DefaultOpen;
    if (needs_tree_reveal && is_ancestor) {
        desc.flags |= ui::TreeNodeFlag::ForceOpen;
    }

    auto res = ui::tree_node(desc, [&]() {
        show_directory_node(root_path, root_path, domain);
    });

    if (domain == AssetBrowserDomain::App) {
        attach_folder_drop_targets(root_path);
    }

    if (res.is_clicked) {
        navigate_to(root_path, domain);
    }
}

void AssetBrowserView::show_directory_node(const Path& dir_path, const Path& domain_root, AssetBrowserDomain domain)
{
    std::error_code ec;
    Vector<Path>    subdirs;
    for (const auto& entry : fs::directory_iterator(dir_path, ec)) {
        if (entry.is_directory(ec) && entry.path().extension() != ".import") {
            subdirs.push_back(entry.path());
        }
    }
    std::sort(subdirs.begin(), subdirs.end());

    for (const auto& sub_path : subdirs) {
        String folder_name = to_string(sub_path.filename());
        bool   is_selected = (active_domain == domain && curr == sub_path);

        // check if subfolder has its own child subdirectories
        bool has_children = false;
        for (const auto& child_entry : fs::directory_iterator(sub_path, ec)) {
            if (child_entry.is_directory(ec) && child_entry.path().extension() != ".import") {
                has_children = true;
                break;
            }
        }

        ulong node_id = std::hash<String>{}(to_string(sub_path));

        // auto-open if current directory is inside this sub_path and a navigation event occurred
        auto rel         = fs::relative(curr, sub_path, ec);
        bool is_ancestor = (!ec && !rel.empty() && *rel.begin() != "..");

        ui::TreeItemDescriptor desc;
        desc.id          = node_id;
        desc.label       = folder_name.c_str();
        desc.icon        = LYRA_ICON_FOLDER;
        desc.is_selected = is_selected;
        if (!has_children) {
            desc.flags |= ui::TreeNodeFlag::Leaf;
        }
        if (needs_tree_reveal && is_ancestor) {
            desc.flags |= ui::TreeNodeFlag::ForceOpen;
        }

        auto res = has_children ? ui::tree_node(desc, [&]() {
            show_directory_node(sub_path, domain_root, domain);
        })
                                : ui::tree_node(desc);

        if (domain == AssetBrowserDomain::App) {
            attach_folder_drop_targets(sub_path);
        }

        if (res.is_clicked) {
            navigate_to(sub_path, domain);
        }
    }
}

void AssetBrowserView::show_status_bar(AppContext&)
{
    ui::row([&]() {
        char count_buf[128];
        snprintf(count_buf, sizeof(count_buf), " %zu items  |  %zu selected", files.size() + folders.size(), selection.size());
        ui::label(count_buf, ui::StatusRole::Muted);

        ui::spacer();

        if (auto ams = get_asset_server()) {
            auto stats = ams->get_pipeline_stats();
            char status_buf[256];
            snprintf(status_buf, sizeof(status_buf), "[Assets: %s | %u Cooked]",
                stats.watching ? "Watching" : "Idle", stats.completed_count);
            ui::label(status_buf, stats.watching ? ui::StatusRole::Success : ui::StatusRole::Muted);
        }

        show_import_indicator();

        ui::separator();
        ui::slider("icon_size", &icon_size, 64.0f, 256.0f, "%.0f px", 120.0f);
    });
}

void AssetBrowserView::show_modals(AppContext& context)
{
    show_new_scene_dialog();
    show_new_material_dialog();
    show_new_pipeline_dialog();
    show_new_file_dialog();
    show_new_folder_dialog();
    show_rename_dialog();
    show_delete_dialog(context);
}

void AssetBrowserView::show_breadcrumb()
{
    Vector<ui::BreadcrumbItem> items;
    items.reserve(breadcrumbs.size() + 1);

    bool is_sys  = (active_domain == AssetBrowserDomain::Sys);
    bool is_root = breadcrumbs.empty();

    // root domain breadcrumb item
    items.push_back({is_sys ? "Engine" : "Project",
        is_sys ? LYRA_ICON_SYSTEM : LYRA_ICON_HOME,
        [this, is_sys]() {
            navigate_to(is_sys ? sys_root : app_root, active_domain);
        },
        is_root ? (is_sys ? "Engine Core (sys://) [Read-Only] (Click to refresh)" : "Project Workspace (app://) (Click to refresh)")
                : (is_sys ? "Engine Core (sys://) [Read-Only] - Click to return to engine root" : "Project Workspace (app://) - Click to return to project root")});

    for (usize i = 0; i < breadcrumbs.size(); ++i) {
        const auto& bc      = breadcrumbs[i];
        const bool  is_last = (i == breadcrumbs.size() - 1);
        items.push_back({bc.name.c_str(),
            is_last ? LYRA_ICON_FOLDER : nullptr,
            [&bc, is_last, this]() {
                if (is_last) {
                    update_directory(bc.path, true);
                } else {
                    navigate_to(bc.path, active_domain);
                }
            },
            is_last ? "Current directory (Click to refresh)" : nullptr});
    }

    ui::breadcrumb(items);
}

void AssetBrowserView::show_dir_files(AppContext& context)
{
    Vector2 mouse_pos = ui::get_mouse_pos();

    // explorer / finder style background click logic:
    // when clicking on empty background (no item hovered or active), start marquee drag selection
    if (ui::is_panel_hovered() && !ui::is_any_item_hovered() && !ui::is_any_item_active()) {
        if (ui::is_mouse_clicked(MouseButton::LEFT)) {
            is_marquee_selecting = true;
            marquee_start_pos    = mouse_pos;
            initial_selection    = ui::is_key_down(KeyButton::CTRL) ? selection.items : Vector<String>();
            if (!ui::is_key_down(KeyButton::CTRL)) {
                selection.clear();
            }
        }
    }

    bool is_releasing = false;
    Rect marquee_rect;
    if (is_marquee_selecting) {
        if (!ui::is_mouse_down(MouseButton::LEFT) || ui::is_mouse_released(MouseButton::LEFT)) {
            is_releasing = true;
        }
        marquee_rect = Rect(
            Vector2(std::min(marquee_start_pos.x, mouse_pos.x), std::min(marquee_start_pos.y, mouse_pos.y)),
            Vector2(std::max(marquee_start_pos.x, mouse_pos.x), std::max(marquee_start_pos.y, mouse_pos.y)));
        selection.items = initial_selection;
    }

    auto handle_marquee = [&](StringView name) {
        if (is_marquee_selecting) {
            Vector2 pos = ui::get_cursor_screen_pos();
            Rect    item_rect(pos, Vector2(pos.x + icon_size + 4.0f, pos.y + icon_size + 34.0f));
            if (marquee_rect.overlaps(item_rect)) {
                if (!selection.is_selected(name)) {
                    selection.items.emplace_back(name);
                }
            }
        }
    };

    String filter(search_filter);
    auto   matches_filter = [&](StringView name) {
        if (filter.empty()) return true;
        String n(name);
        std::transform(n.begin(), n.end(), n.begin(), ::tolower);
        String f(filter);
        std::transform(f.begin(), f.end(), f.begin(), ::tolower);
        return n.find(f) != String::npos;
    };

    Vector<String> visible_folders;
    for (const auto& folder : folders) {
        if (matches_filter(folder)) {
            visible_folders.push_back(folder);
        }
    }

    Vector<String> visible_files;
    for (const auto& file : files) {
        if (matches_filter(file) && matches_type_filter(file, type_filter)) {
            visible_files.push_back(file);
        }
    }

    auto sort_names = [&](Vector<String>& list, bool by_ext) {
        std::sort(list.begin(), list.end(), [&](const String& a, const String& b) {
            if (by_ext && sort_mode == AssetSortMode::TYPE_ASC) {
                String ea = absl::AsciiStrToLower(Path(a).extension().string());
                String eb = absl::AsciiStrToLower(Path(b).extension().string());
                if (ea != eb) {
                    return ea < eb;
                }
            }
            String la = absl::AsciiStrToLower(a);
            String lb = absl::AsciiStrToLower(b);
            if (sort_mode == AssetSortMode::NAME_DESC) {
                return la > lb;
            }
            return la < lb;
        });
    };
    sort_names(visible_folders, false);
    sort_names(visible_files, true);

    if (view_mode == AssetViewMode::GRID) {
        ui::grid("files_grid", icon_size + 4.0f, [&]() {
            for (const auto& folder : visible_folders) {
                ui::grid_item([&]() {
                    handle_marquee(folder);
                    show_item(context, folder, true);
                });
            }

            for (const auto& file : visible_files) {
                ui::grid_item([&]() {
                    handle_marquee(file);
                    show_item(context, file, false);
                });
            }
        });
    } else {
        for (const auto& folder : visible_folders) {
            show_item(context, folder, true);
        }
        for (const auto& file : visible_files) {
            show_item(context, file, false);
        }
    }

    if (is_marquee_selecting && !is_releasing && (marquee_rect.width() > 1.0f || marquee_rect.height() > 1.0f)) {
        ui::draw_selection_rect(marquee_rect.min, marquee_rect.max);
    }

    if (is_releasing) {
        is_marquee_selecting = false;
        initial_selection.clear();
    }

    load_thumbnails(context);
}

void AssetBrowserView::show_create_menu()
{
    ui::menu(LYRA_ICON_NEW_FILE " Create", [&]() {
        ui::menu_item(LYRA_ICON_SCENE " Create Scene", [&]() {
            strncpy_s(new_scene_name, sizeof(new_scene_name), "NewScene", sizeof(new_scene_name) - 1);
            show_new_scene_modal = true;
            open_new_scene_modal = true;
        });
        ui::menu_item(LYRA_ICON_SCENE " Create Material", [&]() {
            strncpy_s(new_material_name, sizeof(new_material_name), "NewMaterial", sizeof(new_material_name) - 1);
            show_new_material_modal = true;
            open_new_material_modal = true;
        });
        ui::menu_item(LYRA_ICON_SETTINGS " Create Pipeline", [&]() {
            strncpy_s(new_pipeline_name, sizeof(new_pipeline_name), "NewPipeline", sizeof(new_pipeline_name) - 1);
            show_new_pipeline_modal = true;
            open_new_pipeline_modal = true;
        });
        ui::separator();
        ui::menu_item(LYRA_ICON_NEW_FILE " Create File", [&]() {
            new_file_name[0]    = '\0';
            show_new_file_modal = true;
            open_new_file_modal = true;
        });
        ui::menu_item(LYRA_ICON_NEW_FOLDER " Create Folder", [&]() {
            new_folder_name[0]    = '\0';
            show_new_folder_modal = true;
            open_new_folder_modal = true;
        });
    });
}

void AssetBrowserView::show_item(AppContext& context, StringView name, bool is_folder)
{
    bool is_sel = selection.is_selected(name);

    auto on_click = [&]() {
        if (ui::is_key_down(KeyButton::CTRL))
            selection.toggle(name);
        else
            selection.select_only(name);
        ++selection_version;
    };

    Path item_path = curr / name;
    auto ext       = absl::AsciiStrToLower(item_path.extension().string());
    auto scene_mgr = context.services.try_get<SceneManager>();

    std::error_code ec_rel;
    Path            rel_path = fs::relative(item_path, root, ec_rel);
    String          sub_path = (!ec_rel && !rel_path.empty() && *rel_path.begin() != "..")
                                   ? rel_path.generic_string()
                                   : item_path.filename().generic_string();
    String          vpath    = VFSPath(get_current_scheme(), sub_path).to_string();

    auto on_double_click = [&, vpath, ext]() {
        if (ext == ".scene" && scene_mgr) {
            (void)open_scene_with_confirm(context, Path(vpath));
        } else if ((ext == ".model" || ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".stl") && scene_mgr) {
            (void)spawn_model_asset(context, vpath);
        }
    };

    if (view_mode == AssetViewMode::LIST) {
        String row_label = String(is_folder ? LYRA_ICON_FOLDER : LYRA_ICON_FILE) + " " + String(name) + "##list_" + String(name);
        ui::row([&]() {
            ui::button(row_label.c_str(), on_click, is_sel ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);
            if (ui::is_item_hovered() && ui::is_mouse_double_clicked(MouseButton::LEFT)) {
                if (is_folder) {
                    navigate_to(curr / name, active_domain);
                } else {
                    on_double_click();
                }
            }
            if (is_folder) {
                ui::drag_drop_source("LYRA_ASSET_MOVE", vpath.c_str(), vpath.size() + 1, [&]() {
                    ui::label(name.data());
                });
                if (!is_read_only()) {
                    attach_folder_drop_targets(item_path);
                }
            } else if (ext == ".model" || ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".stl") {
                ui::drag_drop_source("LYRA_ASSET_MODEL", vpath.c_str(), vpath.size() + 1, [&]() {
                    ui::label(name.data());
                });
            } else if (ext == ".scene") {
                ui::drag_drop_source("LYRA_ASSET_SCENE", vpath.c_str(), vpath.size() + 1, [&]() {
                    ui::label(name.data());
                });
            } else {
                ui::drag_drop_source("LYRA_ASSET_FILE", vpath.c_str(), vpath.size() + 1, [&]() {
                    ui::label(name.data());
                });
            }
            if (!is_folder && !ext.empty()) {
                ui::spacer();
                ui::badge(ext.c_str(), ui::StatusRole::Muted);
            }
        });
    } else if (is_folder) {
        if (folder_icon.valid) {
            ui::card(name.data(), folder_icon.gui_texture.texid, Vector2((float)folder_icon.texture.width, (float)folder_icon.texture.height), name.data(), is_sel, on_click, [&]() {
                navigate_to(curr / name, active_domain);
            },
                icon_size);
        } else {
            ui::card(name.data(), LYRA_ICON_FOLDER, name.data(), is_sel, on_click, [&]() {
                navigate_to(curr / name, active_domain);
            },
                Vector4(1.0f, 0.75f, 0.25f, 1.0f), icon_size);
        }

        ui::drag_drop_source("LYRA_ASSET_MOVE", vpath.c_str(), vpath.size() + 1, [&]() {
            ui::label(name.data());
        });
        if (!is_read_only()) {
            attach_folder_drop_targets(item_path);
        }
    } else {
        auto [id, size] = get_thumbnail(context, name);
        if (id != GUITextureHandle{}) {
            ui::card(name.data(), id, size, name.data(), is_sel, on_click, on_double_click, icon_size);
        } else if (file_icon.valid) {
            ui::card(name.data(), file_icon.gui_texture.texid,
                Vector2((float)file_icon.texture.width, (float)file_icon.texture.height),
                name.data(), is_sel, on_click, on_double_click, icon_size);
        } else {
            ui::card(name.data(), LYRA_ICON_FILE, name.data(), is_sel, on_click, on_double_click, Vector4(0.0f), icon_size);
        }

        if (ext == ".model" || ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".stl") {
            ui::drag_drop_source("LYRA_ASSET_MODEL", vpath.c_str(), vpath.size() + 1, [&]() {
                ui::label(name.data());
            });
        } else if (ext == ".scene") {
            ui::drag_drop_source("LYRA_ASSET_SCENE", vpath.c_str(), vpath.size() + 1, [&]() {
                ui::label(name.data());
            });
        } else {
            ui::drag_drop_source("LYRA_ASSET_FILE", vpath.c_str(), vpath.size() + 1, [&]() {
                ui::label(name.data());
            });
        }
    }

    ui::item_context_menu([&]() {
        if (!is_sel) selection.select_only(name);

        ui::menu_item(LYRA_ICON_FILE " Copy Virtual Path", [&]() {
            ui::set_clipboard_text(vpath.c_str());
        });
        ui::menu_item(LYRA_ICON_FOLDER " Reveal in OS File Browser", [this, item_path]() {
            action_reveal_in_os(item_path);
        });
        if (!is_folder) {
            ui::menu_item(LYRA_ICON_FILE_OPEN " Open in External Editor", [this, item_path]() {
                action_open_external(item_path);
            });
        }
        ui::separator();

        if (selection.size() == 1 && !is_folder) {
            if (ext == ".scene" && scene_mgr) {
                auto scripting = context.services.try_get<ScriptLayer*>();
                bool in_edit   = !scripting || scripting->get_simulation_state() == SimulationState::EDIT;
                ui::menu_item(LYRA_ICON_SCENE " Open Scene", [&]() {
                    (void)open_scene_with_confirm(context, Path(vpath));
                });
                ui::menu_item(LYRA_ICON_SCENE " Load Additive", "", [&]() {
                    if (!in_edit) return;
                    auto res = scene_mgr->load(Path(vpath), LoadMode::ADDITIVE);
                    if (!res) {
                        ui::dialog::alert("Load Failed", "Failed to load scene additively:\n" + vpath + "\n\n" + res.error(), ui::StatusRole::Error);
                    }
                },
                    in_edit);
                ui::separator();
            } else if ((ext == ".model" || ext == ".gltf" || ext == ".glb" || ext == ".obj" || ext == ".stl") && scene_mgr) {
                ui::menu_item(LYRA_ICON_NODE " Spawn in Scene", [&]() {
                    (void)spawn_model_asset(context, vpath);
                });
                ui::separator();
            }
        }

        ui::menu_item(LYRA_ICON_NEW_FILE " Copy", LYRA_EDITOR_MOD_LABEL "+C", [&]() {
            (void)action_copy_selected();
        });

        if (!is_read_only()) {
            ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                (void)action_paste_into_current();
            },
                !clipboard_paths.empty());
            ui::menu_item(LYRA_ICON_NEW_FILE " Duplicate", LYRA_EDITOR_MOD_LABEL "+D", [&]() {
                (void)action_duplicate_selected();
            });
            ui::separator();
            if (selection.size() == 1) {
                ui::menu_item(LYRA_ICON_RENAME " Rename", "F2", [&]() {
                    show_rename_modal = true;
                    open_rename_modal = true;
                    strncpy_s(rename_buffer, sizeof(rename_buffer), selection.items[0].c_str(), sizeof(rename_buffer) - 1);
                });
            }
            if (!is_folder) {
                ui::menu_item(LYRA_ICON_IMPORT " Re-import", [&]() {
                    action_reimport_selected(get_asset_server());
                });
            }
            ui::menu_item(LYRA_ICON_DELETE " Delete", "Del", [&]() {
                show_delete_modal = true;
                open_delete_modal = true;
            });
            ui::separator();
            show_create_menu();
        }
    });
}

void AssetBrowserView::show_context_menu(AppContext&)
{
    ui::panel_context_menu([&]() {
        ui::menu_item(LYRA_ICON_REFRESH " Refresh", [&]() {
            update_directory(curr, true);
        });
        if (!is_read_only()) {
            ui::separator();
            ui::menu_item(LYRA_ICON_IMPORT " Import...", [&]() {
                (void)action_import_file();
            });
            if (!clipboard_paths.empty()) {
                ui::menu_item(LYRA_ICON_NEW_FILE " Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                    (void)action_paste_into_current();
                });
            }
            ui::separator();
            show_create_menu();
        }
    });

    if (open_new_scene_modal) {
        ui::open_modal(LYRA_ICON_SCENE " New Scene");
        open_new_scene_modal = false;
    }
    if (open_new_material_modal) {
        ui::open_modal(LYRA_ICON_SCENE " New Material");
        open_new_material_modal = false;
    }
    if (open_new_pipeline_modal) {
        ui::open_modal(LYRA_ICON_SETTINGS " New Pipeline");
        open_new_pipeline_modal = false;
    }
    if (open_new_file_modal) {
        ui::open_modal(LYRA_ICON_NEW_FILE " New File");
        open_new_file_modal = false;
    }
    if (open_new_folder_modal) {
        ui::open_modal(LYRA_ICON_NEW_FOLDER " New Folder");
        open_new_folder_modal = false;
    }
    if (open_delete_modal) {
        ui::open_modal(LYRA_ICON_DELETE " Delete");
        open_delete_modal = false;
    }
    if (open_rename_modal) {
        ui::open_modal(LYRA_ICON_RENAME " Rename");
        open_rename_modal = false;
    }
}

// --- Actions ---

void AssetBrowserView::action_delete_selected()
{
    if (is_read_only()) return;
    auto ams = get_asset_server();

    for (const auto& target : selection.items) {
        Path p       = curr / target;
        Path rel     = fs::relative(p, root);
        bool deleted = false;
        if (ams) {
            deleted = ams->delete_asset(rel).has_value();
        }
        if (!deleted || fs::exists(p)) {
            Path import_p = p;
            import_p += ".import";
            try {
                if (fs::exists(p)) fs::remove_all(p);
            } catch (const std::exception& e) {
                spdlog::error("Failed to delete {}: {}", p.string(), e.what());
            }
            try {
                if (fs::exists(import_p)) fs::remove_all(import_p);
            } catch (const std::exception& e) {
                spdlog::error("Failed to delete {}: {}", import_p.string(), e.what());
            }
        }
        auto it = thumbnails.find(target);
        if (it != thumbnails.end()) {
            if (it->second.valid) {
                if (auto gui = get_gui_renderer()) {
                    gui->delete_texture(it->second.gui_texture);
                }
            }
            thumbnails.erase(it);
        }
    }
    selection.clear();
    update_directory(curr, true);
}

void AssetBrowserView::action_rename(StringView old_name, StringView new_name)
{
    if (is_read_only()) return;
    if (old_name == new_name) return;
    Path op = curr / old_name;
    Path np = curr / new_name;

    auto ams = get_asset_server();

    if (ams) {
        StringView      scheme = get_current_scheme();
        std::error_code ec;
        Path            rel_op = fs::relative(op, root, ec);
        Path            rel_np = fs::relative(np, root, ec);
        String          vfs_op = VFSPath(scheme, rel_op.generic_string()).to_string();
        String          vfs_np = VFSPath(scheme, rel_np.generic_string()).to_string();
        if (!ams->move_asset(vfs_op, vfs_np)) {
            spdlog::error("Failed to move/rename asset: {} to {}", op.string(), np.string());
        }
    } else {
        try {
            if (fs::exists(np)) {
                spdlog::error("Rename failed: Destination exists");
            } else {
                fs::rename(op, np);
                Path old_import = op;
                old_import += ".import";
                Path new_import = np;
                new_import += ".import";
                if (fs::exists(old_import)) {
                    fs::rename(old_import, new_import);
                }
            }
        } catch (const std::exception& e) {
            spdlog::error("Rename error: {}", e.what());
        }
    }
    selection.select_only(new_name);
    update_directory(curr, true);
}

void AssetBrowserView::action_create_scene(StringView name)
{
    if (is_read_only()) return;
    StringView trimmed = trim_whitespace(name);
    if (trimmed.empty()) return;

    String filename(trimmed);
    if (filename.size() < 6 || filename.substr(filename.size() - 6) != ".scene") {
        filename += ".scene";
    }

    Path new_scene_path = curr / filename;
    try {
        if (fs::exists(new_scene_path)) {
            spdlog::error("Scene create error: Destination exists ({})", new_scene_path.string());
            return;
        }

        SceneAsset new_scene;
        new_scene.root = 0;

        SceneAsset::Node root_node;
        root_node.name = new_scene_path.stem().string();
        root_node.children.push_back(1);
        new_scene.nodes.push_back(root_node);

        SceneAsset::Node cam_node;
        cam_node.name         = "Main Camera";
        Matrix4x4 translation = glm::translate(Matrix4x4(1.0f), Vector3(0.0f, 1.0f, 8.0f));
        Matrix4x4 rotation    = glm::mat4_cast(glm::angleAxis(glm::radians(-20.0f), Vector3(1.0f, 0.0f, 0.0f)));
        cam_node.transform    = translation * rotation;
        cam_node.has_camera   = true;
        new_scene.nodes.push_back(cam_node);

        auto ams = get_asset_server();
        if (ams) {
            (void)ams->save_asset(new_scene, new_scene_path.c_str());
            Path    import_p = new_scene_path.string() + ".import";
            JSON    meta;
            AssetID guid = random_guid();
            meta["guid"] = guid;
            meta["type"] = to_string(SceneAsset::type);
            std::ofstream f(import_p);
            if (f.is_open()) {
                f << meta.dump(4);
                f.close();
            }
            ams->register_asset_entry(guid, new_scene_path, SceneAsset::type);
        }
        update_directory(curr, true);
    } catch (const std::exception& e) {
        spdlog::error("Scene create error: {}", e.what());
    }
}

void AssetBrowserView::action_create_folder(StringView name)
{
    if (is_read_only()) return;
    StringView trimmed = trim_whitespace(name);
    if (trimmed.empty()) return;

    Path p = curr / trimmed;
    try {
        if (fs::exists(p)) {
            spdlog::error("Folder create error: Destination exists ({})", p.string());
        } else if (fs::create_directory(p)) {
            update_directory(curr, true);
        }
    } catch (const std::exception& e) {
        spdlog::error("Folder create error: {}", e.what());
    }
}

void AssetBrowserView::action_create_file(StringView name)
{
    if (is_read_only()) return;
    StringView trimmed = trim_whitespace(name);
    if (trimmed.empty()) return;

    Path p = curr / trimmed;
    try {
        if (fs::exists(p)) {
            spdlog::error("File create error: Destination exists ({})", p.string());
        } else {
            std::ofstream f(p);
            if (f.is_open()) {
                f.close();
                if (ams) ams->notify_source_changed();
                update_directory(curr, true);
            } else {
                spdlog::error("Failed to create file: {}", p.string());
            }
        }
    } catch (const std::exception& e) {
        spdlog::error("File create error: {}", e.what());
    }
}

void AssetBrowserView::action_reimport_selected(AssetServer* ams)
{
    if (!ams) return;
    auto gui = get_gui_renderer();
    for (const auto& sel : selection.items) {
        if (std::find(files.begin(), files.end(), sel) != files.end()) {
            ams->import_asset(fs::relative(curr / sel, root), true);
            auto it = thumbnails.find(sel);
            if (it != thumbnails.end()) {
                if (it->second.valid && gui) {
                    gui->delete_texture(it->second.gui_texture);
                }
                thumbnails.erase(it);
            }
        }
    }
}

// --- Modals ---

void AssetBrowserView::show_input_modal(CString title, bool* p_open, CString prompt, char* buffer, usize buffer_size, CString action_label, FunctionRef<void(StringView)> on_submit)
{
    ui::modal(title, p_open, [&]() {
        ui::label(prompt);
        if (ui::is_panel_appearing()) {
            ui::set_keyboard_focus();
        }
        ui::text_field(title, buffer, buffer_size, [&]() {
            on_submit(buffer);
            *p_open = false;
            ui::close_modal();
        });

        ui::separator();

        ui::row(ui::Alignment::End, [&]() {
            ui::button("Cancel", [&]() {
                *p_open = false;
                ui::close_modal();
            });

            ui::button(action_label, [&]() {
                on_submit(buffer);
                *p_open = false;
                ui::close_modal();
            },
                ui::ButtonRole::Primary);
        });
    });
}

void AssetBrowserView::show_new_scene_dialog()
{
    show_input_modal(LYRA_ICON_SCENE " New Scene", &show_new_scene_modal, "Enter scene name:",
        new_scene_name, sizeof(new_scene_name), "Create", [&](StringView name) {
            action_create_scene(name);
        });
}

void AssetBrowserView::show_new_material_dialog()
{
    show_input_modal(LYRA_ICON_SCENE " New Material", &show_new_material_modal, "Enter material name:",
        new_material_name, sizeof(new_material_name), "Create", [&](StringView name) {
            (void)action_create_material(name);
        });
}

void AssetBrowserView::show_new_pipeline_dialog()
{
    show_input_modal(LYRA_ICON_SETTINGS " New Pipeline", &show_new_pipeline_modal, "Enter pipeline name:",
        new_pipeline_name, sizeof(new_pipeline_name), "Create", [&](StringView name) {
            (void)action_create_pipeline(name);
        });
}

bool AssetBrowserView::can_go_up() const
{
    std::error_code ec;
    return !curr.empty() && !root.empty() && fs::weakly_canonical(curr, ec) != fs::weakly_canonical(root, ec);
}

void AssetBrowserView::action_navigate_up()
{
    if (!can_go_up()) {
        return;
    }
    Path parent = curr.parent_path();
    if (!parent.empty() && is_same_or_descendant(root, parent)) {
        navigate_to(parent, active_domain, true);
    }
}

void AssetBrowserView::handle_panel_shortcuts()
{
    if (!ui::is_panel_focused() || ui::is_any_item_active() || ui::is_text_input_active() || ui::is_modal_active()) {
        return;
    }

    const bool ctrl  = ui::is_key_down(KeyButton::CTRL);
    const bool shift = ui::is_key_down(KeyButton::SHIFT);
    const bool alt   = ui::is_key_down(KeyButton::ALT);

    if (alt && !ctrl && !shift) {
        if (ui::is_key_pressed(KeyButton::LEFT)) {
            action_navigate_back();
            return;
        }
        if (ui::is_key_pressed(KeyButton::RIGHT)) {
            action_navigate_forward();
            return;
        }
        if (ui::is_key_pressed(KeyButton::UP)) {
            action_navigate_up();
            return;
        }
    }

    if (ctrl && !shift && !alt) {
        if (ui::is_key_pressed(KeyButton::A)) {
            action_select_all();
            ui::command::consume_shortcut("edit.select_all");
            return;
        }
        if (ui::is_key_pressed(KeyButton::X)) {
            // Consume Ctrl/Cmd+X while browser is focused so it cannot cut a scene entity behind the panel (4.4).
            ui::command::consume_shortcut("edit.cut");
            return;
        }
        if (ui::is_key_pressed(KeyButton::C)) {
            (void)action_copy_selected();
            ui::command::consume_shortcut("edit.copy");
            return;
        }
        if (ui::is_key_pressed(KeyButton::V)) {
            if (!is_read_only()) {
                (void)action_paste_into_current();
            }
            ui::command::consume_shortcut("edit.paste");
            return;
        }
        if (ui::is_key_pressed(KeyButton::D)) {
            if (!is_read_only()) {
                (void)action_duplicate_selected();
            }
            ui::command::consume_shortcut("edit.duplicate");
            return;
        }
    }

    if (!ctrl && !shift && !alt && ui::is_key_pressed(KeyButton::ESC)) {
        if (!selection.empty()) {
            selection.clear();
            ++selection_version;
        }
        ui::command::consume_shortcut("edit.deselect");
        return;
    }

    if (!ctrl && !shift && !alt && ui::is_key_pressed(KeyButton::F2)) {
        if (!is_read_only() && selection.size() == 1) {
            show_rename_modal = true;
            open_rename_modal = true;
            strncpy_s(rename_buffer, sizeof(rename_buffer), selection.items[0].c_str(), sizeof(rename_buffer) - 1);
        }
        ui::command::consume_shortcut("edit.rename");
        return;
    }

    if (!ctrl && !shift && !alt && (ui::is_key_pressed(KeyButton::DEL) || ui::is_key_pressed(KeyButton::BACKSPACE))) {
        bool any_modal = show_rename_modal || show_new_scene_modal || show_new_material_modal ||
                         show_new_pipeline_modal || show_new_file_modal || show_new_folder_modal || show_delete_modal;
        if (!is_read_only() && !selection.empty() && !any_modal) {
            show_delete_modal = true;
            open_delete_modal = true;
        }
        ui::command::consume_shortcut("edit.delete");
    }
}

void AssetBrowserView::attach_folder_drop_targets(const Path& target_dir)
{
    auto handle_drop = [this, target_dir](const void* data, usize) {
        auto payload = static_cast<CString>(data);
        if (payload) {
            (void)move_asset_to_directory(payload, target_dir);
        }
    };
    ui::drag_drop_target("LYRA_ASSET_FILE", handle_drop);
    ui::drag_drop_target("LYRA_ASSET_MODEL", handle_drop);
    ui::drag_drop_target("LYRA_ASSET_SCENE", handle_drop);
    ui::drag_drop_target("LYRA_ASSET_MOVE", handle_drop);
}

bool AssetBrowserView::action_import_file()
{
    if (is_read_only()) {
        return false;
    }

    ui::dialog::Options opts;
    opts.title  = "Import Asset";
    auto picked = ui::dialog::open_file(opts);
    if (!picked.has_value() || !fs::exists(*picked)) {
        return false;
    }

    std::error_code ec;
    Path            dst = resolve_unique_import_path(curr, picked->filename());
    if (!fs::copy_file(*picked, dst, fs::copy_options::overwrite_existing, ec) || ec) {
        spdlog::error("AssetBrowserView: failed to import '{}' to '{}': {}", picked->string(), dst.string(), ec.message());
        return false;
    }

    if (ams) ams->notify_source_changed();
    if (auto server = get_asset_server(); server && server->has_cooker_for(dst)) {
        Path rel = fs::relative(dst, root, ec);
        if (!ec && !rel.empty()) {
            (void)server->import_asset(rel, false);
        }
    }

    perform_update_directory(curr, true);
    selection.select_only(dst.filename().string());
    ++selection_version;
    return true;
}

bool AssetBrowserView::action_duplicate_selected()
{
    if (is_read_only() || selection.empty()) {
        return false;
    }

    std::error_code ec;
    Vector<String>  created_names;
    auto            server = get_asset_server();

    for (const auto& item : selection.items) {
        Path src = curr / item;
        if (!fs::exists(src, ec)) {
            continue;
        }
        Path dst = resolve_unique_copy_path(curr, src, "_Copy");
        if (server) {
            Path rel_src = fs::relative(src, app_root, ec);
            Path rel_dst = fs::relative(dst, app_root, ec);
            if (!ec) {
                String vfs_src = VFSPath(vfs::SchemeApp, rel_src.generic_string()).to_string();
                String vfs_dst = VFSPath(vfs::SchemeApp, rel_dst.generic_string()).to_string();
                auto   res     = server->duplicate_asset(vfs_src, vfs_dst);
                if (!res) {
                    spdlog::error("AssetBrowserView: duplicate failed: {}", res.error());
                    ui::dialog::alert("Duplicate Failed", res.error(), ui::StatusRole::Error);
                    continue;
                }
                created_names.push_back(dst.filename().string());
                continue;
            }
            ec.clear();
        }
        if (fs::is_directory(src, ec)) {
            fs::copy(src, dst, fs::copy_options::recursive, ec);
        } else {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        }
        if (ec) {
            ec.clear();
            continue;
        }
        created_names.push_back(dst.filename().string());
    }

    if (created_names.empty()) {
        return false;
    }

    perform_update_directory(curr, true);
    selection.items = std::move(created_names);
    ++selection_version;
    return true;
}

bool AssetBrowserView::action_copy_selected()
{
    if (selection.empty()) {
        return false;
    }

    clipboard_paths.clear();
    std::error_code ec;
    for (const auto& item : selection.items) {
        Path p = curr / item;
        if (fs::exists(p, ec)) {
            clipboard_paths.push_back(std::move(p));
        }
    }
    return !clipboard_paths.empty();
}

bool AssetBrowserView::action_paste_into_current()
{
    if (is_read_only() || clipboard_paths.empty()) {
        return false;
    }

    std::error_code ec;
    Vector<String>  pasted_names;
    auto            server = get_asset_server();

    for (const auto& src : clipboard_paths) {
        if (!fs::exists(src, ec)) {
            continue;
        }
        Path dst = curr / src.filename();
        if (fs::exists(dst, ec)) {
            dst = resolve_unique_copy_path(curr, src, "_Copy");
        }
        if (fs::is_directory(src, ec) && is_same_or_descendant(src, dst)) {
            continue;
        }
        if (server) {
            Path rel_src = fs::relative(src, app_root, ec);
            Path rel_dst = fs::relative(dst, app_root, ec);
            if (!ec) {
                String vfs_src = VFSPath(vfs::SchemeApp, rel_src.generic_string()).to_string();
                String vfs_dst = VFSPath(vfs::SchemeApp, rel_dst.generic_string()).to_string();
                auto   res     = server->duplicate_asset(vfs_src, vfs_dst);
                if (!res) {
                    spdlog::error("AssetBrowserView: paste failed: {}", res.error());
                    ui::dialog::alert("Paste Failed", res.error(), ui::StatusRole::Error);
                    continue;
                }
                pasted_names.push_back(dst.filename().string());
                continue;
            }
            ec.clear();
        }
        if (fs::is_directory(src, ec)) {
            fs::copy(src, dst, fs::copy_options::recursive, ec);
        } else {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
        }
        if (ec) {
            ec.clear();
            continue;
        }
        pasted_names.push_back(dst.filename().string());
    }

    if (pasted_names.empty()) {
        return false;
    }

    perform_update_directory(curr, true);
    selection.items = std::move(pasted_names);
    ++selection_version;
    return true;
}

void AssetBrowserView::action_select_all()
{
    selection.items.clear();
    String filter_lower = absl::AsciiStrToLower(String(search_filter));
    auto   matches      = [&](StringView name) {
        if (filter_lower.empty()) return true;
        return absl::AsciiStrToLower(String(name)).find(filter_lower) != String::npos;
    };

    for (const auto& folder : folders) {
        if (matches(folder)) {
            selection.items.push_back(folder);
        }
    }
    for (const auto& file : files) {
        if (matches(file) && matches_type_filter(file, type_filter)) {
            selection.items.push_back(file);
        }
    }
    ++selection_version;
}

bool AssetBrowserView::move_asset_to_directory(StringView src_vpath_or_path, const Path& target_dir)
{
    if (is_read_only() || src_vpath_or_path.empty() || target_dir.empty()) {
        return false;
    }

    std::error_code ec;
    if (!fs::exists(target_dir, ec) || !fs::is_directory(target_dir, ec)) {
        return false;
    }

    Path    src_path;
    VFSPath vp = VFSPath::parse(src_vpath_or_path);
    if (vp.is_valid()) {
        if (vp.scheme != vfs::SchemeApp) {
            return false;
        }
        src_path = app_root / Path(vp.path);
    } else {
        Path raw(src_vpath_or_path);
        src_path = raw.is_absolute() ? raw : (app_root / raw);
    }

    if (!fs::exists(src_path, ec)) {
        return false;
    }
    if (fs::weakly_canonical(src_path.parent_path(), ec) == fs::weakly_canonical(target_dir, ec)) {
        return false;
    }
    if (fs::is_directory(src_path, ec) && is_same_or_descendant(src_path, target_dir)) {
        return false;
    }

    Path dst_path = target_dir / src_path.filename();
    if (fs::exists(dst_path, ec)) {
        return false;
    }

    bool moved  = false;
    auto server = get_asset_server();
    if (server) {
        // AssetServer is authoritative for both regular files and managed directories (H7).
        Path rel_src = fs::relative(src_path, app_root, ec);
        Path rel_dst = fs::relative(dst_path, app_root, ec);
        if (ec) {
            ui::dialog::alert("Move Failed", "Unable to resolve asset paths for move.", ui::StatusRole::Error);
            return false;
        }
        String vfs_src = VFSPath(vfs::SchemeApp, rel_src.generic_string()).to_string();
        String vfs_dst = VFSPath(vfs::SchemeApp, rel_dst.generic_string()).to_string();
        auto   res     = server->move_asset(vfs_src, vfs_dst);
        if (!res) {
            spdlog::error("AssetBrowserView: move_asset failed: {}", res.error());
            ui::dialog::alert("Move Failed", res.error(), ui::StatusRole::Error);
            return false;
        }
        moved = true;
    } else if (fs::exists(src_path, ec)) {
        fs::rename(src_path, dst_path, ec);
        if (ec) {
            return false;
        }
        Path old_import = Path(src_path.string() + ".import");
        Path new_import = Path(dst_path.string() + ".import");
        if (fs::exists(old_import, ec)) {
            fs::rename(old_import, new_import, ec);
        }
        moved = true;
    }

    if (moved) {
        perform_update_directory(curr, true);
    }
    return moved;
}

bool AssetBrowserView::action_create_material(StringView name)
{
    if (is_read_only()) {
        return false;
    }
    StringView trimmed = trim_whitespace(name);
    if (trimmed.empty()) {
        return false;
    }

    String filename(trimmed);
    String lower = absl::AsciiStrToLower(filename);
    if (lower.size() < 9 || lower.substr(lower.size() - 9) != ".material") {
        filename += ".material";
    }

    Path            dst = curr / filename;
    std::error_code ec;
    if (fs::exists(dst, ec)) {
        return false;
    }

    MaterialAsset mat{};
    mat.shader_id = "lyra:Standard";

    bool saved = false;
    if (auto server = get_asset_server()) {
        saved = server->save_asset(mat, dst.string().c_str()).has_value();
    }
    if (!saved) {
        auto saver = MaterialAsset::saver();
        if (saver.save) {
            saved = saver.save(&mat, dst.string().c_str());
        }
    }
    if (!saved) {
        return false;
    }

    if (auto server = get_asset_server()) {
        Path rel = fs::relative(dst, root, ec);
        if (!ec && !rel.empty()) {
            String  vpath = VFSPath(get_current_scheme(), rel.generic_string()).to_string();
            AssetID guid  = random_guid();
            server->register_asset_entry(guid, Path(vpath), MaterialAsset::type);
        }
    }

    perform_update_directory(curr, true);
    selection.select_only(dst.filename().string());
    ++selection_version;
    return true;
}

bool AssetBrowserView::action_create_pipeline(StringView name)
{
    if (is_read_only()) {
        return false;
    }
    StringView trimmed = trim_whitespace(name);
    if (trimmed.empty()) {
        return false;
    }

    String filename(trimmed);
    String lower = absl::AsciiStrToLower(filename);
    if (lower.size() < 9 || lower.substr(lower.size() - 9) != ".pipeline") {
        filename += ".pipeline";
    }

    Path            dst = curr / filename;
    std::error_code ec;
    if (fs::exists(dst, ec)) {
        return false;
    }

    PipelineAsset pipe{};
    pipe.pipeline_type         = PipelineType::RENDER;
    pipe.shader.module         = "sys://Shaders/Forward.slang";
    pipe.shader.vertex_entry   = "vsmain";
    pipe.shader.fragment_entry = "fsmain";

    std::ofstream f(dst, std::ios::trunc);
    if (!f.is_open()) {
        return false;
    }
    f << pipe.serialize_toml();
    f.close();

    if (auto server = get_asset_server()) {
        Path rel = fs::relative(dst, root, ec);
        if (!ec && !rel.empty()) {
            String  vpath = VFSPath(get_current_scheme(), rel.generic_string()).to_string();
            AssetID guid  = random_guid();
            server->register_asset_entry(guid, Path(vpath), PipelineAsset::type);
        }
    }

    perform_update_directory(curr, true);
    selection.select_only(dst.filename().string());
    ++selection_version;
    return true;
}

void AssetBrowserView::action_reveal_in_os(const Path& path) const
{
    std::error_code ec;
    if (path.empty() || !fs::exists(path, ec)) {
        return;
    }
#if defined(__APPLE__)
    String cmd = "open -R " + quote_shell_arg(path);
    (void)std::system(cmd.c_str());
#elif defined(_WIN32)
    String cmd = "explorer /select," + quote_shell_arg(path);
    (void)std::system(cmd.c_str());
#else
    Path   dir = fs::is_directory(path, ec) ? path : path.parent_path();
    String cmd = "xdg-open " + quote_shell_arg(dir);
    (void)std::system(cmd.c_str());
#endif
}

void AssetBrowserView::action_open_external(const Path& path) const
{
    std::error_code ec;
    if (path.empty() || !fs::exists(path, ec)) {
        return;
    }
#if defined(__APPLE__)
    String cmd = "open " + quote_shell_arg(path);
    (void)std::system(cmd.c_str());
#elif defined(_WIN32)
    String cmd = "start \"\" " + quote_shell_arg(path);
    (void)std::system(cmd.c_str());
#else
    String cmd = "xdg-open " + quote_shell_arg(path);
    (void)std::system(cmd.c_str());
#endif
}

void AssetBrowserView::show_new_folder_dialog()
{
    show_input_modal(LYRA_ICON_NEW_FOLDER " New Folder", &show_new_folder_modal, "Enter folder name:",
        new_folder_name, sizeof(new_folder_name), "Create", [&](StringView name) {
            action_create_folder(name);
        });
}

void AssetBrowserView::show_new_file_dialog()
{
    show_input_modal(LYRA_ICON_NEW_FILE " New File", &show_new_file_modal, "Enter file name:",
        new_file_name, sizeof(new_file_name), "Create", [&](StringView name) {
            action_create_file(name);
        });
}

void AssetBrowserView::show_rename_dialog()
{
    show_input_modal(LYRA_ICON_RENAME " Rename", &show_rename_modal, "Enter new name:",
        rename_buffer, sizeof(rename_buffer), "Rename", [&](StringView name) {
            if (!selection.empty()) {
                action_rename(selection.items[0], name);
            }
        });
}

void AssetBrowserView::show_delete_dialog(AppContext&)
{
    ui::modal(LYRA_ICON_DELETE " Delete", &show_delete_modal, [&]() {
        if (selection.size() == 1) {
            ui::label("Are you sure you want to delete:");
            ui::label(selection.items[0].c_str(), ui::StatusRole::Error);
        } else {
            char del_buf[128];
            snprintf(del_buf, sizeof(del_buf), "Are you sure you want to delete %zu selected items?", selection.size());
            ui::label(del_buf);
        }

        ui::label("This action cannot be undone.", ui::StatusRole::Muted);
        ui::separator();

        ui::row(ui::Alignment::End, [&]() {
            ui::button("Cancel", [&]() {
                show_delete_modal = false;
                ui::close_modal();
            });

            ui::button("Delete", [&]() {
                action_delete_selected();
                show_delete_modal = false;
                ui::close_modal();
            },
                ui::ButtonRole::Danger);
        });
    });
}

void AssetBrowserView::update_directory(const Path& path, bool force)
{
    next_path     = path;
    needs_refresh = true;
    force_refresh = force;
}

void AssetBrowserView::perform_update_directory(const Path& path, bool force)
{
    if (!force && curr == path) return;
    curr = path;
    files.clear();
    folders.clear();
    all_items.clear();
    breadcrumbs.clear();
    selection.clear();
    is_marquee_selecting = false;
    initial_selection.clear();

    if (auto gui = get_gui_renderer()) {
        for (auto& [name, thumb] : thumbnails) {
            if (thumb.valid) {
                gui->delete_texture(thumb.gui_texture);
            }
        }
    }
    thumbnails.clear();

    auto relative = fs::relative(curr, root);
    Path b_path   = root;
    for (const auto& part : relative) {
        if (part == ".") continue;
        b_path /= part;
        breadcrumbs.push_back({to_string(part), b_path});
    }

    for (const auto& entry : fs::directory_iterator(curr)) {
        if (entry.path().extension() == ".import") continue;
        String rel = to_string(fs::relative(entry.path(), curr));
        if (entry.is_directory())
            folders.push_back(rel);
        else
            files.push_back(rel);
    }

    // sort and build all_items
    std::sort(folders.begin(), folders.end());
    std::sort(files.begin(), files.end());

    all_items.reserve(folders.size() + files.size());
    for (const auto& f : folders)
        all_items.push_back(f);
    for (const auto& f : files)
        all_items.push_back(f);
}

void AssetBrowserView::handle_file_drop(AppContext& context)
{
    auto window = context.services.get<Window*>();

    if (!ui::is_panel_hovered())
        return;

    if (!window->get_input_state().has_dropped_files())
        return;

    if (is_read_only()) {
        ui::dialog::alert("Read-Only", "Cannot import files into the read-only engine assets domain (sys://).", ui::StatusRole::Warning);
        return;
    }

    for (const auto& path_str : window->get_input_state().get_dropped_files()) {
        Path src(path_str);
        Path dst = curr / src.filename();
        try {
            fs::copy_file(src, dst, fs::copy_options::overwrite_existing);
            if (ams) ams->notify_source_changed();
            spdlog::info("Copied dropped file to: {}", dst.string());
        } catch (const std::exception& e) {
            spdlog::error("Failed to copy dropped file {}: {}", path_str, e.what());
        }
    }
    update_directory(curr, true);
}

void AssetBrowserView::show_import_indicator()
{
    AssetPipelineStats stats{};
    if (auto ams = get_asset_server()) {
        stats = ams->get_pipeline_stats();
    }

    if (stats.pending_count > 0) {
        if (!was_cooking) {
            was_cooking             = true;
            session_success         = 0;
            session_failure         = 0;
            session_start_completed = stats.completed_count;
            session_start_failed    = stats.failed_count;
        }
        notification_timer = 0.0f;
    } else if (was_cooking) {
        was_cooking        = false;
        session_success    = stats.completed_count >= session_start_completed ? (stats.completed_count - session_start_completed) : 0;
        session_failure    = stats.failed_count >= session_start_failed ? (stats.failed_count - session_start_failed) : 0;
        notification_timer = 5.0f;
        for (auto it = thumbnails.begin(); it != thumbnails.end();) {
            if (!it->second.valid) {
                thumbnails.erase(it++);
            } else {
                ++it;
            }
        }
    } else if (notification_timer > 0.0f) {
        float dt = 0.016f;
        if (context) {
            if (auto clock = context->services.try_get<FrameTimeContext*>()) {
                dt = clock->delta_time;
            }
        }
        notification_timer = std::max(0.0f, notification_timer - dt);
    }

    if (!was_cooking && notification_timer <= 0.0f)
        return;

    if (was_cooking) {
        char buf[128];
        if (!stats.current_asset.empty()) {
            snprintf(buf, sizeof(buf), LYRA_ICON_IMPORT " Cooking %u (%s)...", stats.pending_count, stats.current_asset.c_str());
        } else {
            snprintf(buf, sizeof(buf), LYRA_ICON_IMPORT " Cooking %u asset%s...", stats.pending_count, stats.pending_count > 1 ? "s" : "");
        }
        ui::badge(buf, ui::StatusRole::Info);
    } else {
        char buf[128];
        snprintf(buf, sizeof(buf), "Import finished: %u ok, %u failed", session_success, session_failure);
        ui::badge(buf, session_failure > 0 ? ui::StatusRole::Error : ui::StatusRole::Success);
    }
}

std::pair<GUITextureHandle, Vector2> AssetBrowserView::get_thumbnail(AppContext& context, StringView name)
{
    auto it = thumbnails.find(String(name));
    if (it != thumbnails.end()) {
        if (it->second.valid) {
            return {it->second.gui_texture.texid,
                Vector2((float)it->second.texture.width, (float)it->second.texture.height)};
        }
        return {GUITextureHandle{}, Vector2(0.0f, 0.0f)};
    }

    // not in cache, check if we should queue it
    auto name_str = String(name);
    auto q_it     = std::find_if(queued_thumbnails.begin(), queued_thumbnails.end(), [&](const auto& p) {
        return p.first == name_str;
    });

    if (q_it == queued_thumbnails.end()) {
        // not in queue, check .import file
        Path import_path = curr / (name_str + ".import");
        if (fs::exists(import_path)) {
            try {
                std::ifstream f(import_path);

                JSON j = JSON::parse(f);
                if (j.contains("thumbnail") && j["thumbnail"].is_string()) {
                    auto   thumb_rel   = j["thumbnail"].get<String>();
                    String thumb_vpath = VFSPath::has_protocol(thumb_rel)
                                             ? thumb_rel
                                             : VFSPath(get_current_scheme(), thumb_rel).to_string();
                    auto   loader      = context.services.try_get<FileLoader*>();
                    if (loader && loader->exists(thumb_vpath.c_str())) {
                        queued_thumbnails.push_back({name_str, thumb_vpath});
                    }
                    // if file not ready on disk yet, do not mark invalid; retry next frame
                } else {
                    // .import has no thumbnail field; mark as invalid for this session
                    thumbnails[name_str] = {{}, {}, false};
                }
            } catch (...) {
            }
        }
        // if .import doesn't exist yet, do not mark invalid so it loads once cooked
    }

    return {GUITextureHandle{}, Vector2(0.0f, 0.0f)};
}

Vector<std::pair<String, AssetBrowserView::ThumbnailTexture>> AssetBrowserView::upload_rgba_textures(Vector<TextureUploadEntry>& entries, GUIRenderer* gui)
{
    if (entries.empty() || !gui) return {};

    auto& device    = RHI::get_current_device();
    auto& adapter   = RHI::get_current_adapter();
    uint  alignment = adapter.properties.texture_row_pitch_alignment;

    struct StagedItem
    {
        String   name;
        int      w         = 0;
        int      h         = 0;
        uint8_t* pixels    = nullptr;
        uint     row_pitch = 0;
        uint     offset    = 0;
    };

    Vector<StagedItem> staged;
    staged.reserve(entries.size());

    uint staging_size = 0;
    for (auto& entry : entries) {
        if (!entry.pixels || entry.width <= 0 || entry.height <= 0) {
            if (entry.pixels) stbi_image_free(entry.pixels);
            continue;
        }

        uint row_pitch = (entry.width * 4 + alignment - 1) & ~(alignment - 1);
        uint img_size  = row_pitch * entry.height;
        uint offset    = (staging_size + 255) & ~255; // 256 byte alignment

        staged.push_back({std::move(entry.name), entry.width, entry.height, entry.pixels, row_pitch, offset});
        staging_size = offset + img_size;
    }

    if (staged.empty()) return {};

    GPUBufferDescriptor buf_desc{};
    buf_desc.size     = staging_size;
    buf_desc.usage    = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
    GPUBuffer staging = device.create_buffer(buf_desc);

    staging.map(GPUMapMode::WRITE);
    auto mapped = staging.get_mapped_range();
    for (const auto& item : staged) {
        for (int i = 0; i < item.h; i++) {
            std::memcpy(mapped.data + item.offset + item.row_pitch * i, item.pixels + item.w * 4 * i, item.w * 4);
        }
    }
    staging.unmap();

    GPUCommandBuffer cmdbuffer = execute([&]() {
        auto desc = GPUCommandBufferDescriptor{};
        return device.create_command_buffer(desc);
    });

    Vector<std::pair<String, ThumbnailTexture>> results;
    results.reserve(staged.size());

    for (const auto& item : staged) {
        GPUTextureDescriptor tex_desc{};
        tex_desc.size      = {(uint)item.w, (uint)item.h, 1};
        tex_desc.format    = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage     = GPUTextureUsage::COPY_DST | GPUTextureUsage::TEXTURE_BINDING;
        GPUTexture texture = device.create_texture(tex_desc);

        GPUTexelCopyBufferInfo src_info{};
        src_info.buffer         = staging;
        src_info.offset         = item.offset;
        src_info.bytes_per_row  = item.row_pitch;
        src_info.rows_per_image = item.h;

        GPUTexelCopyTextureInfo dst_info{};
        dst_info.texture = texture;
        dst_info.aspect  = GPUTextureAspect::COLOR;

        cmdbuffer.resource_barrier(state_transition(texture, undefined_texture_state(), copy_dst_texture_state()));
        cmdbuffer.copy_buffer_to_texture(src_info, dst_info, {(uint)item.w, (uint)item.h, 1});
        cmdbuffer.resource_barrier(state_transition(texture, copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::PIXEL_SHADING)));

        GUITexture gui_tex = gui->create_texture(texture, texture.create_view());
        results.push_back({item.name, ThumbnailTexture{texture, gui_tex, true}});

        stbi_image_free(item.pixels);
    }

    cmdbuffer.submit();
    device.wait();

    staging.destroy();
    return results;
}

void AssetBrowserView::load_thumbnails(AppContext& context)
{
    if (queued_thumbnails.empty()) return;

    auto loader = context.services.try_get<FileLoader*>();
    auto gui    = get_gui_renderer();
    if (!loader || !gui) {
        queued_thumbnails.clear();
        return;
    }

    Vector<TextureUploadEntry> entries;
    for (const auto& [name, path] : queued_thumbnails) {
        if (!loader->exists(path.c_str())) {
            continue;
        }
        auto content = loader->read<uint8_t>(path.c_str());
        if (!content || content->empty()) {
            thumbnails[name] = {{}, {}, false};
            continue;
        }

        int      w = 0, h = 0, c = 0;
        stbi_uc* data = stbi_load_from_memory(content->data(), static_cast<int>(content->size()), &w, &h, &c, STBI_rgb_alpha);
        if (!data || w <= 0 || h <= 0) {
            if (data) stbi_image_free(data);
            thumbnails[name] = {{}, {}, false};
            continue;
        }

        entries.push_back({name, w, h, data});
    }

    queued_thumbnails.clear();

    if (!entries.empty()) {
        auto uploaded = upload_rgba_textures(entries, gui);
        for (auto& [name, thumb] : uploaded) {
            thumbnails[name] = thumb;
        }
    }
}

AssetBrowserView::ThumbnailTexture AssetBrowserView::create_texture_from_memory(const void* data, usize size, GUIRenderer* gui)
{
    if (!data || size == 0 || !gui) {
        return {};
    }

    int      w = 0, h = 0, c = 0;
    stbi_uc* pixels = stbi_load_from_memory(static_cast<const stbi_uc*>(data), static_cast<int>(size), &w, &h, &c, STBI_rgb_alpha);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) stbi_image_free(pixels);
        return {};
    }

    Vector<TextureUploadEntry> entries;
    entries.push_back({"", w, h, pixels});
    auto uploaded = upload_rgba_textures(entries, gui);
    if (!uploaded.empty()) {
        return uploaded[0].second;
    }

    return {};
}

void AssetBrowserView::load_editor_icons()
{
    if (folder_icon.valid && file_icon.valid) return;
    auto gui = get_gui_renderer();
    if (!gui) return;

    try {
        auto fs = cmrc::editor::get_filesystem();
        if (!folder_icon.valid && fs.exists("Icons/folder.png")) {
            auto f      = fs.open("Icons/folder.png");
            folder_icon = create_texture_from_memory(f.begin(), f.size(), gui);
        }
        if (!file_icon.valid && fs.exists("Icons/file.png")) {
            auto f    = fs.open("Icons/file.png");
            file_icon = create_texture_from_memory(f.begin(), f.size(), gui);
        }
    } catch (const std::exception& e) {
        spdlog::warn("Failed to load editor icons from CMRC: {}", e.what());
    }
}
