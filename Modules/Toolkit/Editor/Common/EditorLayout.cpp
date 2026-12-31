#include <fstream>

#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Config.h>

#include "EditorLayout.h"
#include "EditorActions.h"
#include "EditorCommands.h"
#include "Panels/ConsoleView.h"
#include "Panels/HierarchyView.h"

#define LYRA_WORKSPACE_BAR_WINDOW_NAME (LYRA_ICON_SETTINGS " Workspace")

using namespace lyra;

static String resolve_rhi_backend_name(AppContext& context)
{
    if (auto api = RHI::api(); api && api->get_api_name) {
        if (CString name = api->get_api_name(); name && name[0] != '\0') {
            return String(name);
        }
    }
    if (auto app = context.services.try_get<Application*>()) {
        return String(enum_to_string(app->get_graphics_descriptor().backend));
    }
    return "Unknown";
}

static String resolve_renderer_display_name(AppContext& context)
{
    auto rm = context.services.try_get<RendererManager*>();
    if (!rm) {
        return "None";
    }
    if (auto backend = rm->get_active_backend()) {
        return String(enum_to_string(*backend));
    }
    if (!rm->get_active_name().empty()) {
        return rm->get_active_name();
    }
    return "None";
}

static String format_fps_status(float fps, float frame_time_ms)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "%.0f FPS (%.1f ms)", fps, frame_time_ms);
    return String(buf);
}

// -----------------------------------------------------------------------------
// EditorLayout
// -----------------------------------------------------------------------------

ui::workspace::WorkspaceLayout EditorLayout::preset_layout(EditorLayoutPreset preset)
{
    ui::workspace::WorkspaceLayout layout{};
    layout.top = 0.085f;

    switch (preset) {
        case EditorLayoutPreset::DEFAULT:
            layout.left             = 0.18f;
            layout.right            = 0.24f;
            layout.bottom           = 0.28f;
            layout.left_full_height = true;
            break;
        case EditorLayoutPreset::LOOKDEV:
            layout.left             = 0.16f;
            layout.right            = 0.30f;
            layout.bottom           = 0.22f;
            layout.left_full_height = false;
            break;
        case EditorLayoutPreset::PROFILING:
            layout.left             = 0.16f;
            layout.right            = 0.22f;
            layout.bottom           = 0.40f;
            layout.left_full_height = false;
            break;
        case EditorLayoutPreset::WIDE_VIEWPORT:
            layout.left             = 0.0f;
            layout.right            = 0.0f;
            layout.bottom           = 0.0f;
            layout.left_full_height = true;
            break;
    }
    return layout;
}

CString EditorLayout::preset_name(EditorLayoutPreset preset)
{
    switch (preset) {
        case EditorLayoutPreset::DEFAULT:
            return "Default";
        case EditorLayoutPreset::LOOKDEV:
            return "Lookdev";
        case EditorLayoutPreset::PROFILING:
            return "Profiling";
        case EditorLayoutPreset::WIDE_VIEWPORT:
            return "Wide";
    }
    return "Default";
}

EditorLayout::EditorLayout(const EditorLayoutDescriptor& descriptor, const Path& storage_path)
    : descriptor(descriptor),
      storage_path(storage_path)
{
    if (this->descriptor.layout.top <= 0.0f) {
        this->descriptor.layout.top = 0.085f;
    }
    if (this->descriptor.layout.left > 0.0f) {
        expanded_left_ratio = this->descriptor.layout.left;
    }
    if (this->descriptor.layout.right > 0.0f) {
        expanded_right_ratio = this->descriptor.layout.right;
    }
    if (this->descriptor.layout.bottom > 0.0f) {
        expanded_bottom_ratio = this->descriptor.layout.bottom;
    }
    load_state_from_disk();
}

void EditorLayout::bind(Application& app)
{
    app.get_services().add<EditorLayout*>(this);
    app.bind<AppEvent::UPDATE, &EditorLayout::update>(*this);
}

void EditorLayout::sync_panel_visibility(AppContext& context) const
{
    auto vis = context.services.try_get<EditorPanelVisibility*>();
    if (!vis) {
        return;
    }

    switch (active_preset) {
        case EditorLayoutPreset::DEFAULT:
            vis->show_all();
            break;
        case EditorLayoutPreset::LOOKDEV:
            vis->show_scene       = true;
            vis->show_hierarchy   = true;
            vis->show_inspector   = true;
            vis->show_environment = true;
            vis->show_assets      = true;
            vis->show_console     = false;
            break;
        case EditorLayoutPreset::PROFILING:
            vis->show_scene       = true;
            vis->show_hierarchy   = true;
            vis->show_inspector   = true;
            vis->show_environment = false;
            vis->show_assets      = false;
            vis->show_console     = true;
            break;
        case EditorLayoutPreset::WIDE_VIEWPORT:
            vis->show_scene       = true;
            vis->show_hierarchy   = false;
            vis->show_inspector   = false;
            vis->show_environment = false;
            vis->show_assets      = false;
            vis->show_console     = false;
            break;
    }

    if (left_collapsed) {
        vis->show_hierarchy = false;
    }
    if (right_collapsed) {
        vis->show_inspector   = false;
        vis->show_environment = false;
    }
    if (bottom_collapsed) {
        vis->show_assets  = false;
        vis->show_console = false;
    }
}

void EditorLayout::load_state_from_disk()
{
    if (storage_path.empty()) {
        return;
    }
    std::error_code ec;
    if (!fs::exists(storage_path, ec) || !fs::is_regular_file(storage_path, ec)) {
        return;
    }
    try {
        std::ifstream f(storage_path);
        if (!f.is_open()) {
            return;
        }
        JSON j = JSON::parse(f);
        if (!j.is_object()) {
            return;
        }

        if (j.contains("preset") && j["preset"].is_string()) {
            String p = j["preset"].get<String>();
            if (p == "LOOKDEV") {
                active_preset = EditorLayoutPreset::LOOKDEV;
            } else if (p == "PROFILING") {
                active_preset = EditorLayoutPreset::PROFILING;
            } else if (p == "WIDE_VIEWPORT") {
                active_preset = EditorLayoutPreset::WIDE_VIEWPORT;
            } else {
                active_preset = EditorLayoutPreset::DEFAULT;
            }
            descriptor.layout = preset_layout(active_preset);
        }
        if (j.contains("left_collapsed") && j["left_collapsed"].is_boolean()) {
            left_collapsed = j["left_collapsed"].get<bool>();
            if (left_collapsed) descriptor.layout.left = 0.0f;
        }
        if (j.contains("right_collapsed") && j["right_collapsed"].is_boolean()) {
            right_collapsed = j["right_collapsed"].get<bool>();
            if (right_collapsed) descriptor.layout.right = 0.0f;
        }
        if (j.contains("bottom_collapsed") && j["bottom_collapsed"].is_boolean()) {
            bottom_collapsed = j["bottom_collapsed"].get<bool>();
            if (bottom_collapsed) descriptor.layout.bottom = 0.0f;
        }
        pending_visibility_sync = true;
    } catch (...) {
        // ignore malformed cache files
    }
}

void EditorLayout::save_state_to_disk() const
{
    if (storage_path.empty()) {
        return;
    }
    try {
        if (storage_path.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(storage_path.parent_path(), ec);
        }
        JSON j;
        j["preset"]           = String(enum_to_string(active_preset));
        j["left_collapsed"]   = left_collapsed;
        j["right_collapsed"]  = right_collapsed;
        j["bottom_collapsed"] = bottom_collapsed;

        std::ofstream f(storage_path, std::ios::trunc);
        if (f.is_open()) {
            f << j.dump(2);
        }
    } catch (...) {
        // non-fatal cache write error
    }
}

void EditorLayout::apply_preset(AppContext& context, EditorLayoutPreset preset)
{
    active_preset     = preset;
    descriptor.layout = preset_layout(preset);

    left_collapsed   = (descriptor.layout.left <= 0.0f);
    right_collapsed  = (descriptor.layout.right <= 0.0f);
    bottom_collapsed = (descriptor.layout.bottom <= 0.0f);

    if (!left_collapsed) expanded_left_ratio = descriptor.layout.left;
    if (!right_collapsed) expanded_right_ratio = descriptor.layout.right;
    if (!bottom_collapsed) expanded_bottom_ratio = descriptor.layout.bottom;

    sync_panel_visibility(context);

    ui::workspace::reset_layout();
    save_state_to_disk();
}

void EditorLayout::set_left_collapsed(AppContext& context, bool collapsed)
{
    left_collapsed = collapsed;
    if (collapsed) {
        if (descriptor.layout.left > 0.0f) {
            expanded_left_ratio = descriptor.layout.left;
        }
        descriptor.layout.left = 0.0f;
    } else {
        descriptor.layout.left = (expanded_left_ratio > 0.0f) ? expanded_left_ratio : 0.18f;
    }

    if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
        vis->show_hierarchy = !collapsed;
    }

    ui::workspace::reset_layout();
    save_state_to_disk();
}

void EditorLayout::set_right_collapsed(AppContext& context, bool collapsed)
{
    right_collapsed = collapsed;
    if (collapsed) {
        if (descriptor.layout.right > 0.0f) {
            expanded_right_ratio = descriptor.layout.right;
        }
        descriptor.layout.right = 0.0f;
    } else {
        descriptor.layout.right = (expanded_right_ratio > 0.0f) ? expanded_right_ratio : 0.24f;
    }

    if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
        vis->show_inspector   = !collapsed;
        vis->show_environment = !collapsed;
    }

    ui::workspace::reset_layout();
    save_state_to_disk();
}

void EditorLayout::set_bottom_collapsed(AppContext& context, bool collapsed)
{
    bottom_collapsed = collapsed;
    if (collapsed) {
        if (descriptor.layout.bottom > 0.0f) {
            expanded_bottom_ratio = descriptor.layout.bottom;
        }
        descriptor.layout.bottom = 0.0f;
    } else {
        descriptor.layout.bottom = (expanded_bottom_ratio > 0.0f) ? expanded_bottom_ratio : 0.28f;
    }

    if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
        vis->show_assets  = !collapsed;
        vis->show_console = !collapsed;
    }

    ui::workspace::reset_layout();
    save_state_to_disk();
}

void EditorLayout::toggle_left_sidebar(AppContext& context)
{
    set_left_collapsed(context, !left_collapsed);
}

void EditorLayout::toggle_right_sidebar(AppContext& context)
{
    set_right_collapsed(context, !right_collapsed);
}

void EditorLayout::toggle_bottom_panel(AppContext& context)
{
    set_bottom_collapsed(context, !bottom_collapsed);
}

EditorStatusSnapshot EditorLayout::collect_status(AppContext& context) const
{
    EditorStatusSnapshot snap{};
    snap.rhi_backend   = resolve_rhi_backend_name(context);
    snap.renderer_name = resolve_renderer_display_name(context);

    float dt           = (smoothed_dt > 1e-6f) ? smoothed_dt : (1.0f / 60.0f);
    snap.frame_time_ms = dt * 1000.0f;
    snap.fps           = 1.0f / dt;

    if (auto selection = context.services.try_get<HierarchyView::Selection*>()) {
        snap.selection_count = selection->count();
    }
    if (auto scene_mgr = context.services.try_get<SceneManager*>()) {
        snap.scene_dirty = scene_mgr->is_dirty();
        snap.scene_name  = scene_mgr->get_active_name();
    }
    if (auto ams = context.services.try_get<AssetServer*>()) {
        snap.assets_watching = ams->is_watching();
    }
    if (auto console = context.services.try_get<ConsoleView*>()) {
        auto counts        = console->get_level_counts();
        snap.warning_count = counts[static_cast<usize>(LogLevel::warn)];
        snap.error_count   = counts[static_cast<usize>(LogLevel::err)] + counts[static_cast<usize>(LogLevel::critical)];
    }

    return snap;
}

void EditorLayout::open_console_from_status(AppContext& context)
{
    if (bottom_collapsed) {
        set_bottom_collapsed(context, false);
    }
    if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
        vis->show_console = true;
    }
}

void EditorLayout::render_activity_controls(AppContext& context)
{
    auto vis = context.services.try_get<EditorPanelVisibility*>();

    if (vis) {
        ui::toggle_button(LYRA_ICON_TREE, vis->show_hierarchy, [&](bool val) {
            vis->show_hierarchy = val;
            if (val && left_collapsed) {
                set_left_collapsed(context, false);
            }
        });
        ui::tooltip("Hierarchy Panel");

        ui::toggle_button(LYRA_ICON_INSPECTOR, vis->show_inspector, [&](bool val) {
            vis->show_inspector = val;
            if (val && right_collapsed) {
                set_right_collapsed(context, false);
            }
        });
        ui::tooltip("Inspector Panel");

        ui::toggle_button(LYRA_ICON_SUN, vis->show_environment, [&](bool val) {
            vis->show_environment = val;
            if (val && right_collapsed) {
                set_right_collapsed(context, false);
            }
        });
        ui::tooltip("Environment & Post-Process Panel");

        ui::toggle_button(LYRA_ICON_FOLDER, vis->show_assets, [&](bool val) {
            vis->show_assets = val;
            if (val && bottom_collapsed) {
                set_bottom_collapsed(context, false);
            }
        });
        ui::tooltip("Asset Browser Panel");

        ui::toggle_button(LYRA_ICON_CONSOLE, vis->show_console, [&](bool val) {
            vis->show_console = val;
            if (val && bottom_collapsed) {
                set_bottom_collapsed(context, false);
            }
        });
        ui::tooltip("Console Panel");
    }

    ui::separator();

    // collapsible sidebar toggles
    ui::toggle_button("L", !left_collapsed, [&](bool show) {
        set_left_collapsed(context, !show);
    });
    ui::tooltip("Toggle Left Sidebar (" LYRA_EDITOR_MOD_LABEL "+B)");

    ui::toggle_button("B", !bottom_collapsed, [&](bool show) {
        set_bottom_collapsed(context, !show);
    });
    ui::tooltip("Toggle Bottom Panel (" LYRA_EDITOR_MOD_LABEL "+J)");

    ui::toggle_button("R", !right_collapsed, [&](bool show) {
        set_right_collapsed(context, !show);
    });
    ui::tooltip("Toggle Right Sidebar");

    ui::separator();

    // workspace layout presets
    constexpr EditorLayoutPreset k_presets[] = {
        EditorLayoutPreset::DEFAULT,
        EditorLayoutPreset::LOOKDEV,
        EditorLayoutPreset::PROFILING,
        EditorLayoutPreset::WIDE_VIEWPORT,
    };
    for (EditorLayoutPreset preset : k_presets) {
        bool active = (active_preset == preset);
        ui::button(preset_name(preset), [&, preset]() {
            apply_preset(context, preset);
        },
            active ? ui::ButtonRole::Primary : ui::ButtonRole::Ghost);
    }
}

void EditorLayout::render_status_controls(AppContext& context)
{
    EditorStatusSnapshot status = collect_status(context);

    String backend_badge = status.rhi_backend + " · " + status.renderer_name;
    ui::badge(backend_badge.c_str(), ui::StatusRole::Info);

    String perf_text = format_fps_status(status.fps, status.frame_time_ms);
    ui::label(perf_text.c_str(), ui::StatusRole::Muted);

    String sel_text = std::to_string(status.selection_count) + " sel";
    ui::label(sel_text.c_str(), ui::StatusRole::Muted);

    if (status.scene_dirty) {
        ui::badge("Modified", ui::StatusRole::Warning);
    }
    if (status.assets_watching) {
        ui::badge("Watch", ui::StatusRole::Success);
    }

    String         diag_label = String(LYRA_ICON_ERROR) + " " + std::to_string(status.error_count) +
                                "  " + LYRA_ICON_WARN + " " + std::to_string(status.warning_count);
    ui::ButtonRole diag_role  = ui::ButtonRole::Ghost;
    if (status.error_count > 0) {
        diag_role = ui::ButtonRole::Danger;
    } else if (status.warning_count > 0) {
        diag_role = ui::ButtonRole::Warning;
    }
    ui::button(diag_label.c_str(), [&]() {
        open_console_from_status(context);
    },
        diag_role);
    ui::tooltip("Open Console (Errors & Warnings)");
}

void EditorLayout::render_workspace_shell_bar(AppContext& context)
{
    ui::workspace::dock_default(LYRA_WORKSPACE_BAR_WINDOW_NAME, ui::Area::Top);

    ui::panel(LYRA_WORKSPACE_BAR_WINDOW_NAME, ui::PanelFlag::NoScroll, [&]() {
        ui::row([&]() {
            render_activity_controls(context);
            ui::spacer();
            render_status_controls(context);
        });
    });
}

void EditorLayout::update(AppContext& context)
{
    if (auto time = context.services.try_get<FrameTimeContext*>()) {
        if (time->delta_time > 1e-5f && time->delta_time < 1.0f) {
            smoothed_dt = smoothed_dt * 0.9f + time->delta_time * 0.1f;
        }
    }

    if (pending_visibility_sync) {
        pending_visibility_sync = false;
        sync_panel_visibility(context);
    }

    ui::workspace::dockspace(descriptor.flags, descriptor.layout);
    render_workspace_shell_bar(context);
}
