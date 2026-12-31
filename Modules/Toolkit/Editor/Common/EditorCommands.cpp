#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/FileSystem.hpp>
#include <Lyra/InputSystem.hpp>

#include "EditorTruth.h"
#include "EditorLayout.h"
#include "EditorActions.h"
#include "EditorCommands.h"
#include "Panels/SceneView.h"
#include "Panels/HierarchyView.h"
#include "Panels/AssetBrowserView.h"

using namespace lyra;

static bool   s_show_new_scene_modal = false;
static bool   s_open_new_scene_modal = false;
static char   s_new_scene_name[128]  = "Untitled";
static bool   s_show_rename_modal    = false;
static bool   s_open_rename_modal    = false;
static Entity s_entity_to_rename     = entt::null;
static char   s_rename_buffer[256]   = "";

static bool is_edit_mode_available(AppContext& context)
{
    if (auto truth = context.services.try_get<EditorTruth*>()) {
        return truth->is_edit_mode();
    }
    return true;
}

static bool is_camera_capturing(AppContext& context)
{
    if (auto scene_view = context.services.try_get<SceneView*>()) {
        return scene_view->is_camera_capturing();
    }
    return false;
}

static bool is_panel_consuming_command(AppContext& context, StringView command_id)
{
    if (auto browser = context.services.try_get<AssetBrowserView*>()) {
        if (browser->did_consume_command(command_id)) {
            return true;
        }
    }
    return false;
}

static bool confirm_save_unpersisted_components(SceneManager& scene_mgr, bool& out_has_unpersisted)
{
    auto unpersisted    = scene_mgr.find_unpersisted_components();
    out_has_unpersisted = !unpersisted.empty();
    if (!out_has_unpersisted) {
        return true;
    }

    String msg = "The following component type(s) are not yet persisted by SceneAsset and would be omitted from the saved file:\n\n";
    for (const auto& name : unpersisted) {
        msg += "  - " + name + "\n";
    }
    msg += "\nSave the supported scene data anyway? (The scene will remain marked unsaved.)";
    return ui::dialog::confirm("Unpersisted Scene Components", msg);
}

void lyra::reset_editor_modals()
{
    s_show_new_scene_modal = false;
    s_open_new_scene_modal = false;
    strcpy_s(s_new_scene_name, sizeof(s_new_scene_name), "Untitled");

    s_show_rename_modal = false;
    s_open_rename_modal = false;
    s_entity_to_rename  = entt::null;
    s_rename_buffer[0]  = '\0';
}

bool lyra::request_rename_entity(AppContext& context, Entity entity)
{
    auto world = context.services.try_get<World*>();
    if (!world) {
        return false;
    }

    Entity target = (entity != entt::null) ? entity : get_selected_entity(context);
    if (!is_editable_entity(context, target)) {
        return false;
    }

    s_entity_to_rename = target;
    if (auto name_comp = world->registry.try_get<NodeName>(target)) {
        strncpy_s(s_rename_buffer, sizeof(s_rename_buffer), name_comp->name.c_str(), sizeof(s_rename_buffer) - 1);
        s_rename_buffer[sizeof(s_rename_buffer) - 1] = '\0';
    } else {
        s_rename_buffer[0] = '\0';
    }
    s_open_rename_modal = true;
    s_show_rename_modal = true;
    return true;
}

void lyra::setup_editor_commands(AppContext& context, Vector<String>& ids)
{
    reset_editor_modals();
    ui::command::close_palette();

    auto add_command = [&ids](ui::CommandDescriptor desc) {
        if (ui::command::get_command(desc.id)) return;
        ids.push_back(desc.id);
        ui::command::register_command(std::move(desc));
    };
    auto reset_input_states = [&context]() {
        if (auto input = context.services.try_get<InputManager*>()) {
            input->reset();
        }
        if (auto window = context.services.try_get<Window*>()) {
            window->reset_input_state();
        }
        ui::clear_input_keys();
    };

    auto to_app_vpath = [&context](const Path& os_path) -> Optional<String> {
        if (auto browser = context.services.try_get<AssetBrowserView>()) {
            std::error_code ec;
            Path            rel = fs::relative(os_path, browser->get_app_root(), ec);
            if (!ec && !rel.empty() && *rel.begin() != "..") {
                return VFSPath(vfs::SchemeApp, rel.generic_string()).to_string();
            }
        }
        return std::nullopt;
    };

    // 1. scene commands
    add_command({
        .id       = "scene.new",
        .category = "Scene",
        .title    = "New Scene",
        .icon     = LYRA_ICON_SCENE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+N",
        .chord    = ButtonChord::key(KeyButton::N, ModifierKey::CTRL),
        .action   = [&context, reset_input_states]() {
            auto scene_mgr = context.services.try_get<SceneManager>();
            if (scene_mgr && scene_mgr->is_dirty()) {
                if (!ui::dialog::confirm("Unsaved Changes", "The active scene has unsaved changes. Discard and create a new scene?")) {
                    return;
                }
            }
            strcpy_s(s_new_scene_name, sizeof(s_new_scene_name), "Untitled");
            s_show_new_scene_modal = true;
            s_open_new_scene_modal = true;
            reset_input_states();
        },
        .is_enabled = [&context]() {
            return context.services.try_get<SceneManager>() != nullptr;
        },
    });

    add_command({
        .id       = "scene.open",
        .category = "Scene",
        .title    = "Open Scene...",
        .icon     = LYRA_ICON_FOLDER,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+O",
        .chord    = ButtonChord::key(KeyButton::O, ModifierKey::CTRL),
        .action   = [&context, reset_input_states, to_app_vpath]() {
            auto scene_mgr = context.services.try_get<SceneManager>();
            if (!scene_mgr) return;
            if (scene_mgr->is_dirty()) {
                if (!ui::dialog::confirm("Unsaved Changes", "The active scene has unsaved changes. Discard and open scene?")) {
                    return;
                }
            }
            ui::dialog::Options opts;
            opts.title    = "Open Scene";
            opts.filters  = {{"Lyra Scene (*.scene)", "*.scene"}};
            auto selected = ui::dialog::open_file(opts);
            reset_input_states();
            if (selected.has_value()) {
                auto vpath = to_app_vpath(*selected);
                if (!vpath) {
                    ui::dialog::alert("Load Failed", "Scenes must reside inside the project assets folder:\n" + selected->string(), ui::StatusRole::Error);
                    return;
                }
                ensure_simulation_stopped(context);
                auto res = scene_mgr->load(Path(*vpath), LoadMode::SINGLE);
                if (!res) {
                    ui::dialog::alert("Load Failed", "Failed to load scene:\n" + *vpath + "\n\n" + res.error(), ui::StatusRole::Error);
                } else if (auto recent = context.services.try_get<EditorRecentScenes*>()) {
                    recent->add(Path(*vpath));
                }
            }
        },
        .is_enabled = [&context]() {
            return context.services.try_get<SceneManager>() != nullptr;
        },
    });

    add_command({
        .id       = "scene.reload",
        .category = "Scene",
        .title    = "Reload / Revert Scene",
        .icon     = LYRA_ICON_RELOAD,
        .action   = [&context, reset_input_states]() {
            (void)reload_active_scene(context);
            reset_input_states();
        },
        .is_enabled = [&context]() {
            auto scene_mgr = context.services.try_get<SceneManager>();
            return scene_mgr && !scene_mgr->get_active_path().empty();
        },
    });

    add_command({
        .id       = "scene.save",
        .category = "Scene",
        .title    = "Save Scene",
        .icon     = LYRA_ICON_SAVE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+S",
        .chord    = ButtonChord::key(KeyButton::S, ModifierKey::CTRL),
        .action   = [&context, reset_input_states]() {
            if (!is_edit_mode_available(context)) return;
            auto scene_mgr = context.services.try_get<SceneManager>();
            if (!scene_mgr) return;
            Path active_path = scene_mgr->get_active_path();
            if (!active_path.empty()) {
                bool has_unpersisted = false;
                if (!confirm_save_unpersisted_components(*scene_mgr, has_unpersisted)) {
                    reset_input_states();
                    return;
                }
                if (auto res = scene_mgr->save_active(); !res) {
                    ui::dialog::alert("Save Failed", "Failed to save active scene:\n" + active_path.string() + "\n\n" + res.error(), ui::StatusRole::Error);
                } else {
                    if (has_unpersisted) {
                        if (auto truth = context.services.try_get<EditorTruth*>()) {
                            truth->invalidate_saved_state();
                        }
                        scene_mgr->set_dirty(true);
                    } else if (auto truth = context.services.try_get<EditorTruth*>()) {
                        truth->mark_saved();
                    }
                    if (auto recent = context.services.try_get<EditorRecentScenes*>()) {
                        recent->add(active_path);
                    }
                }
                reset_input_states();
            } else {
                ui::command::execute("scene.save_as");
            }
        },
        .is_enabled = [&context]() {
            return is_edit_mode_available(context) && context.services.try_get<SceneManager>() != nullptr;
        },
    });

    add_command({
        .id       = "scene.save_as",
        .category = "Scene",
        .title    = "Save Scene As...",
        .icon     = LYRA_ICON_SAVE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+Shift+S",
        .chord    = ButtonChord::key(KeyButton::S, ModifierKey::CTRL | ModifierKey::SHIFT),
        .action   = [&context, reset_input_states, to_app_vpath]() {
            if (!is_edit_mode_available(context)) return;
            auto scene_mgr = context.services.try_get<SceneManager>();
            if (!scene_mgr) return;
            ui::dialog::Options opts;
            opts.title    = "Save Scene As";
            opts.filters  = {{"Lyra Scene (*.scene)", "*.scene"}};
            auto selected = ui::dialog::save_file(opts);
            reset_input_states();
            if (selected.has_value()) {
                Path p = *selected;
                if (p.extension() != ".scene") {
                    p += ".scene";
                }
                auto vpath = to_app_vpath(p);
                if (!vpath) {
                    ui::dialog::alert("Save Failed", "Scenes must be saved inside the project assets folder:\n" + p.string(), ui::StatusRole::Error);
                    return;
                }
                bool has_unpersisted = false;
                if (!confirm_save_unpersisted_components(*scene_mgr, has_unpersisted)) {
                    return;
                }
                if (auto res = scene_mgr->save(Path(*vpath)); !res) {
                    ui::dialog::alert("Save Failed", "Failed to save scene to:\n" + *vpath + "\n\n" + res.error(), ui::StatusRole::Error);
                } else {
                    if (has_unpersisted) {
                        if (auto truth = context.services.try_get<EditorTruth*>()) {
                            truth->invalidate_saved_state();
                        }
                        scene_mgr->set_dirty(true);
                    } else if (auto truth = context.services.try_get<EditorTruth*>()) {
                        truth->mark_saved();
                    }
                    if (auto recent = context.services.try_get<EditorRecentScenes*>()) {
                        recent->add(Path(*vpath));
                    }
                }
            }
        },
        .is_enabled = [&context]() {
            return is_edit_mode_available(context) && context.services.try_get<SceneManager>() != nullptr;
        },
    });

    add_command({
        .id       = "scene.load_additive",
        .category = "Scene",
        .title    = "Load Scene Additive...",
        .icon     = LYRA_ICON_IMPORT,
        .action   = [&context, reset_input_states, to_app_vpath]() {
            if (!is_edit_mode_available(context)) return;
            auto scene_mgr = context.services.try_get<SceneManager>();
            if (!scene_mgr) return;
            ui::dialog::Options opts;
            opts.title    = "Load Scene Additive";
            opts.filters  = {{"Lyra Scene (*.scene)", "*.scene"}};
            auto selected = ui::dialog::open_file(opts);
            reset_input_states();
            if (selected.has_value()) {
                auto vpath = to_app_vpath(*selected);
                if (!vpath) {
                    ui::dialog::alert("Load Failed", "Scenes must reside inside the project assets folder:\n" + selected->string(), ui::StatusRole::Error);
                    return;
                }
                auto res = scene_mgr->load(Path(*vpath), LoadMode::ADDITIVE);
                if (!res) {
                    ui::dialog::alert("Load Failed", "Failed to load scene additively:\n" + *vpath + "\n\n" + res.error(), ui::StatusRole::Error);
                }
            }
        },
        .is_enabled = [&context]() {
            return is_edit_mode_available(context) && context.services.try_get<SceneManager>() != nullptr;
        },
    });

    add_command({
        .id       = "scene.clear_recent",
        .category = "Scene",
        .title    = "Clear Recent Scenes",
        .icon     = LYRA_ICON_DELETE,
        .action   = [&context]() {
            if (auto recent = context.services.try_get<EditorRecentScenes*>()) {
                recent->clear();
            }
        },
        .is_enabled = [&context]() {
            auto recent = context.services.try_get<EditorRecentScenes*>();
            return recent && !recent->empty();
        },
    });

    // 2. edit commands (undo / redo / clipboard / entity edit actions)
    add_command({
        .id       = "edit.undo",
        .category = "Edit",
        .title    = "Undo",
        .icon     = LYRA_ICON_RELOAD,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+Z",
        .chord    = ButtonChord::key(KeyButton::Z, ModifierKey::CTRL),
        .action   = [&context]() {
            if (auto truth = context.services.try_get<EditorTruth*>()) {
                truth->undo(context);
            }
        },
        .is_enabled = [&context]() {
            auto truth = context.services.try_get<EditorTruth*>();
            return truth && truth->is_edit_mode() && truth->can_undo();
        },
    });

    add_command({
        .id       = "edit.redo",
        .category = "Edit",
        .title    = "Redo",
        .icon     = LYRA_ICON_RELOAD,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+Shift+Z",
        .chord    = ButtonChord::key(KeyButton::Z, ModifierKey::CTRL | ModifierKey::SHIFT),
        .action   = [&context]() {
            if (auto truth = context.services.try_get<EditorTruth*>()) {
                truth->redo(context);
            }
        },
        .is_enabled = [&context]() {
            auto truth = context.services.try_get<EditorTruth*>();
            return truth && truth->is_edit_mode() && truth->can_redo();
        },
    });

    add_command({
        .id       = "edit.cut",
        .category = "Edit",
        .title    = "Cut",
        .icon     = LYRA_ICON_DELETE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+X",
        .chord    = ButtonChord::key(KeyButton::X, ModifierKey::CTRL),
        .action   = [&context]() {
            (void)cut_entity_action(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.cut") && is_edit_mode_available(context) && !is_camera_capturing(context) && is_editable_entity(context, get_selected_entity(context));
        },
    });

    add_command({
        .id       = "edit.copy",
        .category = "Edit",
        .title    = "Copy",
        .icon     = LYRA_ICON_NEW_FILE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+C",
        .chord    = ButtonChord::key(KeyButton::C, ModifierKey::CTRL),
        .action   = [&context]() {
            (void)copy_entity_action(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.copy") && !is_camera_capturing(context) && is_editable_entity(context, get_selected_entity(context));
        },
    });

    add_command({
        .id       = "edit.paste",
        .category = "Edit",
        .title    = "Paste",
        .icon     = LYRA_ICON_NEW_FILE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+V",
        .chord    = ButtonChord::key(KeyButton::V, ModifierKey::CTRL),
        .action   = [&context]() {
            (void)paste_entity_action(context);
        },
        .is_enabled = [&context]() {
            auto clipboard = context.services.try_get<EditorClipboard*>();
            return !is_panel_consuming_command(context, "edit.paste") && is_edit_mode_available(context) && !is_camera_capturing(context) && clipboard && clipboard->has_data();
        },
    });

    add_command({
        .id       = "edit.duplicate",
        .category = "Edit",
        .title    = "Duplicate",
        .icon     = LYRA_ICON_NEW_FILE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+D",
        .chord    = ButtonChord::key(KeyButton::D, ModifierKey::CTRL),
        .action   = [&context]() {
            (void)duplicate_entity_action(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.duplicate") && is_edit_mode_available(context) && !is_camera_capturing(context) && is_editable_entity(context, get_selected_entity(context));
        },
    });

    add_command({
        .id       = "edit.rename",
        .category = "Edit",
        .title    = "Rename",
        .icon     = LYRA_ICON_RENAME,
        .shortcut = "F2",
        .chord    = ButtonChord::key(KeyButton::F2),
        .action   = [&context]() {
            (void)request_rename_entity(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.rename") && is_edit_mode_available(context) && !is_camera_capturing(context) && is_editable_entity(context, get_selected_entity(context));
        },
    });

    add_command({
        .id       = "edit.delete",
        .category = "Edit",
        .title    = "Delete",
        .icon     = LYRA_ICON_DELETE,
        .shortcut = "Del",
        .chord    = ButtonChord::key(KeyButton::DEL),
        .action   = [&context]() {
            (void)delete_entity_action(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.delete") && is_edit_mode_available(context) && !is_camera_capturing(context) && is_editable_entity(context, get_selected_entity(context));
        },
    });

    add_command({
        .id       = "edit.select_all",
        .category = "Edit",
        .title    = "Select All",
        .icon     = LYRA_ICON_TREE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+A",
        .chord    = ButtonChord::key(KeyButton::A, ModifierKey::CTRL),
        .action   = [&context]() {
            select_all_entities(context);
        },
        .is_enabled = [&context]() {
            return !is_panel_consuming_command(context, "edit.select_all") && !is_camera_capturing(context) && context.services.try_get<World*>() != nullptr;
        },
    });

    add_command({
        .id       = "edit.deselect",
        .category = "Edit",
        .title    = "Deselect",
        .icon     = LYRA_ICON_TREE,
        .shortcut = "Esc",
        .chord    = ButtonChord::key(KeyButton::ESC),
        .action   = [&context]() {
            clear_selection(context);
        },
        .is_enabled = [&context]() {
            return !is_camera_capturing(context) && get_selected_entity(context) != entt::null;
        },
    });

    // 3. assets commands
    add_command({
        .id       = "assets.reimport_all",
        .category = "Assets",
        .title    = "Reimport All (Force)",
        .icon     = LYRA_ICON_RELOAD,
        .action   = [&context]() {
            if (auto ams = context.services.try_get<AssetServer>()) {
                ams->reimport_all(true);
            }
        },
        .is_enabled = [&context]() {
            return context.services.try_get<AssetServer>() != nullptr;
        },
    });

    add_command({
        .id       = "assets.purge",
        .category = "Assets",
        .title    = "Purge Unused Assets",
        .icon     = LYRA_ICON_DELETE,
        .action   = [&context]() {
            if (auto ams = context.services.try_get<AssetServer>()) {
                ams->purge();
            }
        },
        .is_enabled = [&context]() {
            return context.services.try_get<AssetServer>() != nullptr;
        },
    });

    add_command({
        .id       = "assets.flush",
        .category = "Assets",
        .title    = "Flush Registry to Disk",
        .icon     = LYRA_ICON_SAVE,
        .action   = [&context]() {
            if (auto ams = context.services.try_get<AssetServer>()) {
                ams->flush();
            }
        },
        .is_enabled = [&context]() {
            return context.services.try_get<AssetServer>() != nullptr;
        },
    });

    add_command({
        .id       = "assets.toggle_watching",
        .category = "Assets",
        .title    = "Toggle Watch Source Directory",
        .icon     = LYRA_ICON_SETTINGS,
        .action   = [&context]() {
            if (auto ams = context.services.try_get<AssetServer>()) {
                ams->set_watching(!ams->is_watching());
            }
        },
        .is_enabled = [&context]() {
            return context.services.try_get<AssetServer>() != nullptr;
        },
    });

    // 4. window & layout commands
    add_command({
        .id       = "window.command_palette",
        .category = "Window",
        .title    = "Command Palette",
        .icon     = LYRA_ICON_SEARCH,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+P",
        .chord    = ButtonChord::key(KeyButton::P, ModifierKey::CTRL),
        .action   = []() {
            ui::command::toggle_palette();
        },
    });

    add_command({
        .id       = "window.reset_layout",
        .category = "Window",
        .title    = "Reset Layout",
        .icon     = LYRA_ICON_TREE,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->apply_preset(context, EditorLayoutPreset::DEFAULT);
                return;
            }
            if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
                vis->show_all();
            }
            ui::workspace::reset_layout();
        },
    });

    add_command({
        .id       = "window.toggle_left_sidebar",
        .category = "Window",
        .title    = "Toggle Left Sidebar",
        .icon     = LYRA_ICON_TREE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+B",
        .chord    = ButtonChord::key(KeyButton::B, ModifierKey::CTRL),
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->toggle_left_sidebar(context);
            }
        },
    });

    add_command({
        .id       = "window.toggle_right_sidebar",
        .category = "Window",
        .title    = "Toggle Right Sidebar",
        .icon     = LYRA_ICON_INSPECTOR,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->toggle_right_sidebar(context);
            }
        },
    });

    add_command({
        .id       = "window.toggle_bottom_panel",
        .category = "Window",
        .title    = "Toggle Bottom Panel",
        .icon     = LYRA_ICON_CONSOLE,
        .shortcut = LYRA_EDITOR_MOD_LABEL "+J",
        .chord    = ButtonChord::key(KeyButton::J, ModifierKey::CTRL),
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->toggle_bottom_panel(context);
            }
        },
    });

    add_command({
        .id       = "window.preset.default",
        .category = "Window",
        .title    = "Layout Preset: Default",
        .icon     = LYRA_ICON_TREE,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->apply_preset(context, EditorLayoutPreset::DEFAULT);
            }
        },
    });

    add_command({
        .id       = "window.preset.lookdev",
        .category = "Window",
        .title    = "Layout Preset: Lookdev",
        .icon     = LYRA_ICON_SUN,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->apply_preset(context, EditorLayoutPreset::LOOKDEV);
            }
        },
    });

    add_command({
        .id       = "window.preset.profiling",
        .category = "Window",
        .title    = "Layout Preset: Profiling",
        .icon     = LYRA_ICON_CONSOLE,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->apply_preset(context, EditorLayoutPreset::PROFILING);
            }
        },
    });

    add_command({
        .id       = "window.preset.wide_viewport",
        .category = "Window",
        .title    = "Layout Preset: Wide Viewport",
        .icon     = LYRA_ICON_SCENE,
        .action   = [&context]() {
            if (auto layout = context.services.try_get<EditorLayout*>()) {
                layout->apply_preset(context, EditorLayoutPreset::WIDE_VIEWPORT);
            }
        },
    });

    // 5. console commands
    add_command({
        .id       = "console.clear",
        .category = "Console",
        .title    = "Clear Console Logs",
        .icon     = LYRA_ICON_DELETE,
        .action   = []() {
            get_console_sink()->get_console().clear();
        },
    });

    // 6. entity creation commands
    add_command({
        .id       = "entity.create_empty",
        .category = "Entity",
        .title    = "Create Empty Entity",
        .icon     = LYRA_ICON_NODE,
        .action   = [&context]() {
            (void)create_empty_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_camera",
        .category = "Entity",
        .title    = "Create Camera",
        .icon     = LYRA_ICON_CAMERA,
        .action   = [&context]() {
            (void)create_camera_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_dir_light",
        .category = "Entity",
        .title    = "Create Directional Light",
        .icon     = LYRA_ICON_DIRECTIONAL_LIGHT,
        .action   = [&context]() {
            (void)create_directional_light_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_sun",
        .category = "Entity",
        .title    = "Create Sun",
        .icon     = LYRA_ICON_SUN,
        .action   = [&context]() {
            (void)create_sun_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_point_light",
        .category = "Entity",
        .title    = "Create Point Light",
        .icon     = LYRA_ICON_LIGHT,
        .action   = [&context]() {
            (void)create_point_light_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_spot_light",
        .category = "Entity",
        .title    = "Create Spot Light",
        .icon     = LYRA_ICON_LIGHT,
        .action   = [&context]() {
            (void)create_spot_light_entity(context);
        },
    });

    add_command({
        .id       = "entity.create_cube",
        .category = "Entity",
        .title    = "Create Cube",
        .icon     = LYRA_ICON_MESH,
        .action   = [&context]() {
            (void)create_primitive_entity(context, PrimitiveMeshKind::CUBE);
        },
    });

    add_command({
        .id       = "entity.create_sphere",
        .category = "Entity",
        .title    = "Create Sphere",
        .icon     = LYRA_ICON_MESH,
        .action   = [&context]() {
            (void)create_primitive_entity(context, PrimitiveMeshKind::SPHERE);
        },
    });

    add_command({
        .id       = "entity.create_plane",
        .category = "Entity",
        .title    = "Create Plane",
        .icon     = LYRA_ICON_MESH,
        .action   = [&context]() {
            (void)create_primitive_entity(context, PrimitiveMeshKind::PLANE);
        },
    });

    add_command({
        .id       = "entity.create_cylinder",
        .category = "Entity",
        .title    = "Create Cylinder",
        .icon     = LYRA_ICON_MESH,
        .action   = [&context]() {
            (void)create_primitive_entity(context, PrimitiveMeshKind::CYLINDER);
        },
    });

    add_command({
        .id       = "entity.create_icosphere",
        .category = "Entity",
        .title    = "Create Icosphere",
        .icon     = LYRA_ICON_MESH,
        .action   = [&context]() {
            (void)create_primitive_entity(context, PrimitiveMeshKind::ICOSPHERE);
        },
    });

    // 7. viewport camera commands
    add_command({
        .id       = "view.focus_selected",
        .category = "View",
        .title    = "Focus Selected",
        .icon     = LYRA_ICON_CAMERA,
        .shortcut = "F",
        .action   = [&context]() {
            (void)focus_camera_on_selection(context);
        },
        .is_enabled = [&context]() {
            return !is_camera_capturing(context) && get_selected_entity(context) != entt::null;
        },
    });

    add_command({
        .id       = "view.align_camera_to_view",
        .category = "View",
        .title    = "Align Camera to View",
        .icon     = LYRA_ICON_CAMERA,
        .action   = [&context]() {
            (void)align_camera_to_view(context);
        },
        .is_enabled = [&context]() {
            auto world = context.services.try_get<World*>();
            if (!is_edit_mode_available(context) || !world || !context.services.try_get<SceneView*>()) {
                return false;
            }
            auto cam_view = world->registry.view<Camera, TransformLocal, TransformWorld>();
            return cam_view.begin() != cam_view.end();
        },
    });

    add_command({
        .id       = "view.align_view_to_selected",
        .category = "View",
        .title    = "Align View to Selected",
        .icon     = LYRA_ICON_CAMERA,
        .action   = [&context]() {
            (void)align_view_to_selected(context);
        },
        .is_enabled = [&context]() {
            auto world = context.services.try_get<World*>();
            if (!world || !context.services.try_get<SceneView*>()) {
                return false;
            }
            Entity sel = get_selected_entity(context);
            return sel != entt::null && world->registry.valid(sel) && world->registry.any_of<TransformWorld>(sel);
        },
    });
}

void lyra::render_editor_modals(AppContext& context)
{
    if (s_open_new_scene_modal) {
        ui::open_modal(LYRA_ICON_SCENE " New Scene");
        s_open_new_scene_modal = false;
    }

    if (s_show_new_scene_modal) {
        auto scene_mgr = context.services.try_get<SceneManager>();

        ui::modal(LYRA_ICON_SCENE " New Scene", &s_show_new_scene_modal, [&]() {
            ui::label("Enter scene name:");
            ui::text_field("##new_scene_name", s_new_scene_name, sizeof(s_new_scene_name), [&]() {
                if (s_new_scene_name[0] != '\0' && scene_mgr) {
                    ensure_simulation_stopped(context);
                    scene_mgr->create(s_new_scene_name);
                }
                s_show_new_scene_modal = false;
                ui::close_modal();
            });

            ui::separator();

            ui::row(ui::Alignment::End, [&]() {
                ui::button("Cancel", [&]() {
                    s_show_new_scene_modal = false;
                    ui::close_modal();
                });

                ui::button("Create", [&]() {
                    if (s_new_scene_name[0] != '\0' && scene_mgr) {
                        ensure_simulation_stopped(context);
                        scene_mgr->create(s_new_scene_name);
                    }
                    s_show_new_scene_modal = false;
                    ui::close_modal();
                },
                    ui::ButtonRole::Primary);
            });
        });
    }

    if (s_open_rename_modal) {
        ui::open_modal(LYRA_ICON_RENAME " Rename Node");
        s_open_rename_modal = false;
    }

    if (s_show_rename_modal) {
        auto scene_mgr = context.services.try_get<SceneManager*>();
        auto truth     = context.services.try_get<EditorTruth*>();

        auto apply_rename = [&]() {
            if (s_entity_to_rename != entt::null && s_rename_buffer[0] != '\0') {
                if (auto world = context.services.try_get<World*>()) {
                    if (world->registry.valid(s_entity_to_rename)) {
                        String old_name = "Entity";
                        if (auto name_comp = world->registry.try_get<NodeName>(s_entity_to_rename)) {
                            old_name = name_comp->name;
                        }
                        if (old_name != s_rename_buffer) {
                            if (truth) {
                                truth->begin_modify(*world, s_entity_to_rename, "Rename " + old_name);
                            }
                            world->set_name(SceneNode(s_entity_to_rename), s_rename_buffer);
                            if (truth) {
                                truth->end_modify(*world, s_entity_to_rename);
                            } else if (scene_mgr) {
                                scene_mgr->set_dirty(true);
                            }
                        }
                    }
                }
            }
            s_entity_to_rename  = entt::null;
            s_show_rename_modal = false;
            ui::close_modal();
        };

        ui::modal(LYRA_ICON_RENAME " Rename Node", &s_show_rename_modal, [&]() {
            ui::label("New name:");
            ui::text_field("##rename_node_field", s_rename_buffer, sizeof(s_rename_buffer), apply_rename);
            ui::separator();
            ui::row(ui::Alignment::End, [&]() {
                ui::button("Cancel", [&]() {
                    s_entity_to_rename  = entt::null;
                    s_show_rename_modal = false;
                    ui::close_modal();
                });
                ui::button("Rename", apply_rename, ui::ButtonRole::Primary);
            });
        });
    }
}
