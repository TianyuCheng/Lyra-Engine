#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

#include "EditorTruth.h"
#include "EditorLayout.h"
#include "EditorActions.h"
#include "EditorMenuBar.h"
#include "EditorCommands.h"

using namespace lyra;

static bool is_command_enabled(StringView id)
{
    auto cmd = ui::command::get_command(id);
    if (!cmd) {
        return false;
    }
    return !cmd->is_enabled || cmd->is_enabled();
}

void lyra::render_editor_menubar(AppContext& context)
{
    ui::menubar([&]() {
        ui::menu("Scene", [&]() {
            ui::menu_item("New Scene", LYRA_EDITOR_MOD_LABEL "+N", [&]() {
                ui::command::execute("scene.new");
            });

            ui::menu_item("Open Scene...", LYRA_EDITOR_MOD_LABEL "+O", [&]() {
                ui::command::execute("scene.open");
            });

            ui::menu("Open Recent", [&]() {
                auto recent = context.services.try_get<EditorRecentScenes*>();
                if (!recent || recent->empty()) {
                    ui::menu_item("(No Recent Scenes)", [&]() {
                    },
                        false);
                } else {
                    Vector<String> entries = recent->entries();
                    for (const auto& entry : entries) {
                        ui::menu_item(entry.c_str(), [&context, entry]() {
                            (void)open_scene_with_confirm(context, Path(entry));
                        });
                    }
                    ui::separator();
                    ui::menu_item("Clear Recent Scenes", [&]() {
                        ui::command::execute("scene.clear_recent");
                    });
                }
            });

            ui::menu_item("Reload / Revert Scene", [&]() {
                ui::command::execute("scene.reload");
            },
                is_command_enabled("scene.reload"));

            ui::separator();

            ui::menu_item("Save Scene", LYRA_EDITOR_MOD_LABEL "+S", [&]() {
                ui::command::execute("scene.save");
            });

            ui::menu_item("Save Scene As...", LYRA_EDITOR_MOD_LABEL "+Shift+S", [&]() {
                ui::command::execute("scene.save_as");
            });

            ui::separator();

            ui::menu_item("Load Additive...", [&]() {
                ui::command::execute("scene.load_additive");
            });
        });

        ui::menu("Edit", [&]() {
            auto truth = context.services.try_get<EditorTruth*>();

            String undo_text = "Undo";
            if (truth && truth->can_undo() && !truth->undo_label().empty()) {
                undo_text += " ";
                undo_text += truth->undo_label();
            }
            ui::menu_item(undo_text.c_str(), LYRA_EDITOR_MOD_LABEL "+Z", [&]() {
                ui::command::execute("edit.undo");
            },
                is_command_enabled("edit.undo"));

            String redo_text = "Redo";
            if (truth && truth->can_redo() && !truth->redo_label().empty()) {
                redo_text += " ";
                redo_text += truth->redo_label();
            }
            ui::menu_item(redo_text.c_str(), LYRA_EDITOR_MOD_LABEL "+Shift+Z", [&]() {
                ui::command::execute("edit.redo");
            },
                is_command_enabled("edit.redo"));

            ui::separator();

            ui::menu_item("Cut", LYRA_EDITOR_MOD_LABEL "+X", [&]() {
                ui::command::execute("edit.cut");
            },
                is_command_enabled("edit.cut"));

            ui::menu_item("Copy", LYRA_EDITOR_MOD_LABEL "+C", [&]() {
                ui::command::execute("edit.copy");
            },
                is_command_enabled("edit.copy"));

            ui::menu_item("Paste", LYRA_EDITOR_MOD_LABEL "+V", [&]() {
                ui::command::execute("edit.paste");
            },
                is_command_enabled("edit.paste"));

            ui::separator();

            ui::menu_item("Duplicate", LYRA_EDITOR_MOD_LABEL "+D", [&]() {
                ui::command::execute("edit.duplicate");
            },
                is_command_enabled("edit.duplicate"));

            ui::menu_item("Rename", "F2", [&]() {
                ui::command::execute("edit.rename");
            },
                is_command_enabled("edit.rename"));

            ui::menu_item("Delete", "Del", [&]() {
                ui::command::execute("edit.delete");
            },
                is_command_enabled("edit.delete"));

            ui::separator();

            ui::menu_item("Select All", LYRA_EDITOR_MOD_LABEL "+A", [&]() {
                ui::command::execute("edit.select_all");
            },
                is_command_enabled("edit.select_all"));

            ui::menu_item("Deselect", "Esc", [&]() {
                ui::command::execute("edit.deselect");
            },
                is_command_enabled("edit.deselect"));
        });

        ui::menu("Entity", [&]() {
            ui::menu_item(LYRA_ICON_NODE " Empty Entity", [&]() {
                ui::command::execute("entity.create_empty");
            });

            ui::menu_item(LYRA_ICON_CAMERA " Camera", [&]() {
                ui::command::execute("entity.create_camera");
            });

            ui::menu(LYRA_ICON_LIGHT " Light", [&]() {
                ui::menu_item(LYRA_ICON_SUN " Sun", [&]() {
                    ui::command::execute("entity.create_sun");
                });
                ui::menu_item(LYRA_ICON_DIRECTIONAL_LIGHT " Directional Light", [&]() {
                    ui::command::execute("entity.create_dir_light");
                });
                ui::menu_item(LYRA_ICON_LIGHT " Point Light", [&]() {
                    ui::command::execute("entity.create_point_light");
                });
                ui::menu_item(LYRA_ICON_LIGHT " Spot Light", [&]() {
                    ui::command::execute("entity.create_spot_light");
                });
            });

            ui::menu(LYRA_ICON_MESH " 3D Object", [&]() {
                ui::menu_item(LYRA_ICON_MESH " Cube", [&]() {
                    ui::command::execute("entity.create_cube");
                });
                ui::menu_item(LYRA_ICON_MESH " Sphere", [&]() {
                    ui::command::execute("entity.create_sphere");
                });
                ui::menu_item(LYRA_ICON_MESH " Plane", [&]() {
                    ui::command::execute("entity.create_plane");
                });
                ui::menu_item(LYRA_ICON_MESH " Cylinder", [&]() {
                    ui::command::execute("entity.create_cylinder");
                });
                ui::menu_item(LYRA_ICON_MESH " Icosphere", [&]() {
                    ui::command::execute("entity.create_icosphere");
                });
            });

            ui::separator();

            ui::menu_item(LYRA_ICON_CAMERA " Focus Selected", "F", [&]() {
                ui::command::execute("view.focus_selected");
            },
                is_command_enabled("view.focus_selected"));

            ui::menu_item(LYRA_ICON_CAMERA " Align Camera to View", [&]() {
                ui::command::execute("view.align_camera_to_view");
            },
                is_command_enabled("view.align_camera_to_view"));

            ui::menu_item(LYRA_ICON_CAMERA " Align View to Selected", [&]() {
                ui::command::execute("view.align_view_to_selected");
            },
                is_command_enabled("view.align_view_to_selected"));
        });

        if (auto ams = context.services.try_get<AssetServer>()) {
            ui::menu("Assets", [&]() {
                ui::menu_item("Reimport All (Force)", [&]() {
                    ui::command::execute("assets.reimport_all");
                });
                ui::menu_item("Purge Unused Assets", [&]() {
                    ui::command::execute("assets.purge");
                });
                ui::menu_item("Flush Registry to Disk", [&]() {
                    ui::command::execute("assets.flush");
                });
                ui::separator();
                ui::menu_check_item("Watch Source Directory", ams->is_watching(), [&](const bool&) {
                    ui::command::execute("assets.toggle_watching");
                });
            });
        }

        ui::menu("Window", [&]() {
            if (auto vis = context.services.try_get<EditorPanelVisibility*>()) {
                ui::menu_check_item("Scene", vis->show_scene, [&](const bool& open) {
                    vis->show_scene = open;
                });
                ui::menu_check_item("Hierarchy", vis->show_hierarchy, [&](const bool& open) {
                    vis->show_hierarchy = open;
                });
                ui::menu_check_item("Inspector", vis->show_inspector, [&](const bool& open) {
                    vis->show_inspector = open;
                });
                ui::menu_check_item("Environment", vis->show_environment, [&](const bool& open) {
                    vis->show_environment = open;
                });
                ui::menu_check_item("Asset Browser", vis->show_assets, [&](const bool& open) {
                    vis->show_assets = open;
                });
                ui::menu_check_item("Console", vis->show_console, [&](const bool& open) {
                    vis->show_console = open;
                });
                ui::separator();
            }

            if (auto layout = context.services.try_get<EditorLayout*>()) {
                ui::menu("Layout Presets", [&]() {
                    auto cur = layout->get_active_preset();
                    ui::menu_check_item("Default", cur == EditorLayoutPreset::DEFAULT, [&](const bool&) {
                        ui::command::execute("window.preset.default");
                    });
                    ui::menu_check_item("Lookdev", cur == EditorLayoutPreset::LOOKDEV, [&](const bool&) {
                        ui::command::execute("window.preset.lookdev");
                    });
                    ui::menu_check_item("Profiling", cur == EditorLayoutPreset::PROFILING, [&](const bool&) {
                        ui::command::execute("window.preset.profiling");
                    });
                    ui::menu_check_item("Wide Viewport", cur == EditorLayoutPreset::WIDE_VIEWPORT, [&](const bool&) {
                        ui::command::execute("window.preset.wide_viewport");
                    });
                });

                ui::menu_item("Toggle Left Sidebar", LYRA_EDITOR_MOD_LABEL "+B", [&]() {
                    ui::command::execute("window.toggle_left_sidebar");
                });
                ui::menu_item("Toggle Right Sidebar", [&]() {
                    ui::command::execute("window.toggle_right_sidebar");
                });
                ui::menu_item("Toggle Bottom Panel", LYRA_EDITOR_MOD_LABEL "+J", [&]() {
                    ui::command::execute("window.toggle_bottom_panel");
                });
                ui::separator();
            }

            ui::menu_item("Command Palette", LYRA_EDITOR_MOD_LABEL "+P", [&]() {
                ui::command::toggle_palette();
            });
            ui::separator();
            ui::menu_item("Reset Layout", [&]() {
                ui::command::execute("window.reset_layout");
            });
        });
    });
}
