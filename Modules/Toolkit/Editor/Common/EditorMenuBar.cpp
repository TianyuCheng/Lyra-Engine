#include "EditorTruth.h"
#include "EditorMenuBar.h"
#include <Lyra/Assets.hpp>
#include "EditorCommands.h"
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

using namespace lyra;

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
            });

            String redo_text = "Redo";
            if (truth && truth->can_redo() && !truth->redo_label().empty()) {
                redo_text += " ";
                redo_text += truth->redo_label();
            }
            ui::menu_item(redo_text.c_str(), LYRA_EDITOR_MOD_LABEL "+Shift+Z", [&]() {
                ui::command::execute("edit.redo");
            });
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
                ui::menu_check_item("Watch Source Directory", ams->is_watching(), [&](const bool& watching) {
                    ui::command::execute("assets.toggle_watching");
                });
            });
        }

        ui::menu("Window", [&]() {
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
