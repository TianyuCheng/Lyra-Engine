#include <doctest/doctest.h>

#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"
#include "Common/EditorCommands.h"

using namespace lyra;
using namespace lyra::testing;

static Entity find_entity_by_name(World& world, StringView name)
{
    auto view = world.registry.view<NodeName>();
    for (auto entity : view) {
        if (view.get<NodeName>(entity).name == name) {
            return entity;
        }
    }
    return entt::null;
}

TEST_CASE("editor::undo::commands_shortcuts_and_dirty_sync")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& truth = harness.editor().truth;

    // edit.undo and edit.redo commands are registered with platform-native labels
    auto undo_cmd = ui::command::get_command("edit.undo");
    auto redo_cmd = ui::command::get_command("edit.redo");
    REQUIRE(undo_cmd != nullptr);
    REQUIRE(redo_cmd != nullptr);
    CHECK_EQ(undo_cmd->shortcut, String(LYRA_EDITOR_MOD_LABEL) + "+Z");
    CHECK_EQ(redo_cmd->shortcut, String(LYRA_EDITOR_MOD_LABEL) + "+Shift+Z");
    CHECK_FALSE(truth.can_undo());
    CHECK_FALSE(truth.can_redo());
    CHECK_FALSE(harness.scene_manager().is_dirty());

    // create a PointLight via editor command
    CHECK(ui::command::execute("entity.create_point_light"));
    REQUIRE(harness.step(2));

    Entity light = find_entity_by_name(harness.world(), "PointLight");
    REQUIRE((light != entt::null));
    CHECK(harness.world().any_of<PointLight>(light));
    CHECK(harness.scene_manager().is_dirty());
    CHECK(truth.can_undo());
    CHECK_EQ(truth.undo_label(), "Create PointLight");

    // undo via keyboard shortcut chord (Mod+Z)
    harness.press_chord(KeyButton::Z, ModifierKey::CTRL);
    REQUIRE(harness.step(2));

    CHECK((find_entity_by_name(harness.world(), "PointLight") == entt::null));
    CHECK_FALSE(harness.scene_manager().is_dirty());
    CHECK_FALSE(truth.can_undo());
    CHECK(truth.can_redo());
    CHECK_EQ(truth.redo_label(), "Create PointLight");

    // redo via keyboard shortcut chord (Mod+Shift+Z)
    harness.press_chord(KeyButton::Z, ModifierKey::CTRL | ModifierKey::SHIFT);
    REQUIRE(harness.step(2));

    Entity restored = find_entity_by_name(harness.world(), "PointLight");
    REQUIRE((restored != entt::null));
    CHECK(harness.world().any_of<PointLight>(restored));
    CHECK(harness.scene_manager().is_dirty());
    CHECK(truth.can_undo());
    CHECK_FALSE(truth.can_redo());

    // undo and redo via alternate Ctrl+Y shortcut alias
    harness.press_chord(KeyButton::Z, ModifierKey::CTRL);
    REQUIRE(harness.step(2));
    CHECK((find_entity_by_name(harness.world(), "PointLight") == entt::null));

    harness.press_chord(KeyButton::Y, ModifierKey::CTRL);
    REQUIRE(harness.step(2));
    CHECK((find_entity_by_name(harness.world(), "PointLight") != entt::null));
    CHECK(harness.scene_manager().is_dirty());
}

TEST_CASE("editor::undo::reflected_component_and_selection_safety")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& truth = harness.editor().truth;

    // create PointLight and select it
    CHECK(ui::command::execute("entity.create_point_light"));
    REQUIRE(harness.step(2));

    Entity light = find_entity_by_name(harness.world(), "PointLight");
    REQUIRE((light != entt::null));
    harness.selection().node = SceneNode(light);
    REQUIRE(harness.step(2));

    // modify both TransformLocal and reflected PointLight component using real BindGen descriptors
    float original_intensity = harness.world().get_component<PointLight>(light).intensity;
    truth.begin_modify(harness.world(), light, "Edit PointLight");
    harness.world().get_component<PointLight>(light).intensity    = 1234.5f;
    harness.world().get_component<TransformLocal>(light).position = Vector3(4.0f, 5.0f, 6.0f);
    truth.end_modify(harness.world(), light);
    REQUIRE(harness.step(2));

    // undo restores both TransformLocal and PointLight via BindGen snapshot/restore
    CHECK(ui::command::execute("edit.undo"));
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.world().get_component<PointLight>(light).intensity, doctest::Approx(original_intensity));
    CHECK_EQ(harness.world().get_component<TransformLocal>(light).position, Vector3(0.0f, 0.0f, 0.0f));

    // redo re-applies both edits
    CHECK(ui::command::execute("edit.redo"));
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.world().get_component<PointLight>(light).intensity, doctest::Approx(1234.5f));
    CHECK_EQ(harness.world().get_component<TransformLocal>(light).position, Vector3(4.0f, 5.0f, 6.0f));

    // undo twice: destroys the currently selected entity and clears selection safely without crashing
    CHECK(ui::command::execute("edit.undo"));
    CHECK(ui::command::execute("edit.undo"));
    CHECK((harness.selection().node.entity == entt::null));
    CHECK((find_entity_by_name(harness.world(), "PointLight") == entt::null));
    REQUIRE(harness.step(3));
}

TEST_CASE("editor::undo::save_sync_and_scene_lifecycle_reset")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& truth = harness.editor().truth;

    // make an edit
    CHECK(ui::command::execute("entity.create_camera"));
    REQUIRE(harness.step(2));
    CHECK(harness.scene_manager().is_dirty());
    CHECK(truth.can_undo());

    // save scene: clears dirty flag, keeps undo history intact
    Path save_path = harness.project().get_assets_root() / "UndoSaveSync.scene";
    harness.dialogs().push_save_file(save_path);
    CHECK(ui::command::execute("scene.save_as"));
    REQUIRE(harness.step(2));

    CHECK_FALSE(harness.scene_manager().is_dirty());
    CHECK(truth.is_at_saved_state());
    CHECK(truth.can_undo());

    // undoing past the saved cursor marks scene dirty again; redoing back clears dirty
    CHECK(ui::command::execute("edit.undo"));
    CHECK(harness.scene_manager().is_dirty());
    CHECK_FALSE(truth.is_at_saved_state());

    CHECK(ui::command::execute("edit.redo"));
    CHECK_FALSE(harness.scene_manager().is_dirty());
    CHECK(truth.is_at_saved_state());

    // creating a new scene resets EditorTruth history
    harness.scene_manager().create("FreshUndoScene");
    REQUIRE(harness.step(2));
    CHECK_FALSE(truth.can_undo());
    CHECK_FALSE(truth.can_redo());
    CHECK_EQ(truth.history_size(), 0);
}

TEST_CASE("editor::undo::disabled_during_play_mode")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& truth     = harness.editor().truth;
    auto  scripting = harness.context().services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    // create an entity in Edit mode
    CHECK(ui::command::execute("entity.create_point_light"));
    REQUIRE(harness.step(2));
    CHECK(truth.is_edit_mode());
    CHECK_EQ(truth.undo_count(), 1);

    // switch to Play mode: undo/redo commands are disabled and new commits are ignored
    scripting->set_simulation_state(SimulationState::PLAY);
    CHECK_FALSE(truth.is_edit_mode());

    auto undo_cmd = ui::command::get_command("edit.undo");
    auto redo_cmd = ui::command::get_command("edit.redo");
    REQUIRE(undo_cmd != nullptr);
    REQUIRE(redo_cmd != nullptr);
    CHECK_FALSE(undo_cmd->is_enabled());
    CHECK_FALSE(redo_cmd->is_enabled());
    CHECK_FALSE(truth.undo(harness.context()));

    Entity transient = harness.world().create("RuntimeBullet");
    truth.record_create_subtree(harness.world(), transient, "Create RuntimeBullet");
    CHECK_EQ(truth.undo_count(), 1);

    // return to Edit mode: undo works again
    scripting->set_simulation_state(SimulationState::EDIT);
    CHECK(truth.is_edit_mode());
    CHECK(undo_cmd->is_enabled());
    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(truth.undo_count(), 0);
}
