#include <doctest/doctest.h>

#include <Lyra/Components.hpp>
#include <Lyra/Utilities/Logger.h>

#include "EditorTestHarness.h"
#include "Common/EditorCommands.h"

using namespace lyra;
using namespace lyra::testing;

TEST_CASE("editor::headless::workspace_boot_and_resize")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    CHECK(harness.gui().has_draw_data());

    const auto& canvas = harness.editor().scene.get_canvas();
    CHECK(canvas.get_extent().x > 100.0f);
    CHECK(canvas.get_extent().y > 100.0f);

    // resize window and verify SceneView canvas adapts cleanly
    mockwindow::simulate_resize(harness.window_handle(), 1600, 900);
    REQUIRE(harness.step(3));
    CHECK(canvas.get_extent().x > 100.0f);
    CHECK(canvas.get_extent().y > 100.0f);
}

TEST_CASE("editor::headless::command_palette_and_shortcuts")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    CHECK_FALSE(ui::command::is_palette_open());

    auto palette_cmd = ui::command::get_command("window.command_palette");
    REQUIRE(palette_cmd != nullptr);
    CHECK_EQ(palette_cmd->shortcut, LYRA_EDITOR_MOD_LABEL "+P");

    // Ctrl+P opens command palette immediately on the pressed frame (no 1-frame input lag)
    mockwindow::push_key(harness.window_handle(), KeyButton::CTRL, ButtonState::ON);
    mockwindow::push_key(harness.window_handle(), KeyButton::P, ButtonState::ON);
    REQUIRE(harness.step(1));
    CHECK(ui::command::is_palette_open());

    mockwindow::push_key(harness.window_handle(), KeyButton::P, ButtonState::OFF);
    mockwindow::push_key(harness.window_handle(), KeyButton::CTRL, ButtonState::OFF);
    REQUIRE(harness.step(1));

    // type query and press Enter to execute "Create Camera"
    usize cameras_before = harness.world().registry.view<Camera>().size();
    harness.type_text("Create Camera");
    harness.press_key(KeyButton::ENTER);

    CHECK_FALSE(ui::command::is_palette_open());
    CHECK_EQ(harness.world().registry.view<Camera>().size(), cameras_before + 1);
    CHECK(harness.scene_manager().is_dirty());
}

TEST_CASE("editor::headless::dialog_handler_and_scene_commands")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    // mark active scene dirty so scene.new triggers confirmation dialog
    harness.scene_manager().set_dirty(true);
    CHECK(harness.scene_manager().is_dirty());

    // 1. User declines confirmation -> modal should NOT open
    harness.dialogs().push_confirm(false);
    CHECK(ui::command::execute("scene.new"));
    REQUIRE(harness.step(2));

    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
    CHECK_FALSE(ui::is_modal_active());

    // 2. User accepts confirmation -> New Scene modal opens
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(true);
    CHECK(ui::command::execute("scene.new"));
    REQUIRE(harness.step(2));

    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
    CHECK(ui::is_modal_active());

    // 3. scene.open outside project Assets directory triggers error alert without blocking
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(true);
    harness.dialogs().push_open_file(fs::temp_directory_path() / "outside_project.scene");
    CHECK(ui::command::execute("scene.open"));

    REQUIRE_EQ(harness.dialogs().recorded.size(), 3);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
    CHECK_EQ(harness.dialogs().recorded[1].kind, "open_file");
    CHECK_EQ(harness.dialogs().recorded[2].kind, "alert");
    CHECK_EQ(harness.dialogs().recorded[2].role, ui::StatusRole::Error);
}

TEST_CASE("editor::headless::scene_view_shortcuts_and_camera_capture")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& scene_view = harness.editor().scene;
    CHECK_EQ(scene_view.get_gizmo_operation(), ui::gizmo::Operation::Translate);
    CHECK_EQ(scene_view.get_gizmo_mode(), ui::gizmo::Mode::Local);

    // hover Scene canvas
    Vector2 center = harness.scene_canvas_center();
    harness.move_mouse(center);
    REQUIRE(harness.step(2));
    CHECK(scene_view.is_canvas_hovered());

    // W / E / R / Q viewport shortcuts
    harness.press_key(KeyButton::E);
    CHECK_EQ(scene_view.get_gizmo_operation(), ui::gizmo::Operation::Rotate);

    harness.press_key(KeyButton::R);
    CHECK_EQ(scene_view.get_gizmo_operation(), ui::gizmo::Operation::Scale);

    harness.press_key(KeyButton::W);
    CHECK_EQ(scene_view.get_gizmo_operation(), ui::gizmo::Operation::Translate);

    harness.press_key(KeyButton::Q);
    CHECK_EQ(scene_view.get_gizmo_mode(), ui::gizmo::Mode::World);

    // RMB hold over canvas enters camera capture & locks cursor; release restores normal cursor
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::ON);
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_camera_capturing());
    CHECK_EQ(harness.window().get_cursor_mode(), CursorMode::LOCKED);

    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::OFF);
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_camera_capturing());
    CHECK_EQ(harness.window().get_cursor_mode(), CursorMode::NORMAL);
}

TEST_CASE("editor::headless::scene_view_ray_picking_syncs_selection")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    // place editor camera at (0, 0, 5) looking down -Z and spawn a cube at origin
    auto& scene_view = harness.editor().scene;
    scene_view.set_preview_camera(entt::null);
    scene_view.get_editor_camera().set_pose(Vector3(0.0f, 0.0f, 5.0f), 0.0f, 0.0f);

    SpawnParams params{};
    params.name     = "PickTarget";
    params.position = Vector3(0.0f, 0.0f, 0.0f);
    auto cube       = harness.scene_manager().spawn_cube(params);
    REQUIRE((cube.entity != entt::null));

    // step frames so SceneTree updates world transforms and EditorRenderer updates camera projection
    REQUIRE(harness.step(3));

    CHECK((harness.selection().node.entity == entt::null));

    // click center of Scene canvas -> ray hits cube and selects it across Hierarchy/Inspector
    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == cube.entity));
}

TEST_CASE("editor::headless::console_log_capture_and_clear_command")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& console = get_console_sink()->get_console();
    console.clear();

    auto logger = create_logger("EditorTest", LogLevel::info);
    logger->info("editor-harness-sentinel-message");
    REQUIRE(harness.step(2));

    bool found = false;
    console.for_each([&](const ConsoleLog& log) {
        if (log.payload.find("editor-harness-sentinel-message") != String::npos) {
            found = true;
        }
    });
    CHECK(found);

    CHECK(ui::command::execute("console.clear"));
    REQUIRE(harness.step(1));

    found = false;
    console.for_each([&](const ConsoleLog& log) {
        if (log.payload.find("editor-harness-sentinel-message") != String::npos) {
            found = true;
        }
    });
    CHECK_FALSE(found);
}

TEST_CASE("editor::console::collapse_counts_case_insensitive_and_copy")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& console_view = harness.editor().console;
    auto& console      = get_console_sink()->get_console();
    console.clear();

    auto logger = create_logger("ConsoleUXTest", LogLevel::trace);
    logger->warn("RepeatedWarningMessage");
    logger->warn("RepeatedWarningMessage");
    logger->warn("RepeatedWarningMessage");
    logger->error("MixedCaseShaderError");
    logger->info("StartupComplete");
    REQUIRE(harness.step(2));

    // 1. per-level counts match emitted messages
    auto counts = console_view.get_level_counts();
    CHECK(counts[static_cast<usize>(LogLevel::warn)] >= 3);
    CHECK(counts[static_cast<usize>(LogLevel::err)] >= 1);
    CHECK(counts[static_cast<usize>(LogLevel::info)] >= 1);

    // 2. case-insensitive search filter
    console_view.set_filter_text("mixedcaseshadererror");
    auto filtered = console_view.collect_visible_entries();
    REQUIRE_EQ(filtered.size(), 1);
    CHECK(filtered[0].payload.find("MixedCaseShaderError") != String::npos);

    // 3. collapse identical consecutive messages with count badge + formatted copy
    console_view.set_filter_text("repeatedwarningmessage");
    console_view.set_collapse_duplicates(false);
    CHECK_EQ(console_view.collect_visible_entries().size(), 3);

    console_view.set_collapse_duplicates(true);
    auto collapsed = console_view.collect_visible_entries();
    REQUIRE_EQ(collapsed.size(), 1);
    CHECK_EQ(collapsed[0].count, 3u);

    String copied = console_view.copy_all_visible();
    CHECK(copied.find("RepeatedWarningMessage") != String::npos);
    CHECK(copied.find("(x3)") != String::npos);
    REQUIRE(harness.step(1));

    // reset console filter state
    console_view.set_filter_text("");
    console_view.set_collapse_duplicates(false);
}

TEST_CASE("editor::layout::presets_collapsible_sidebars_and_status_bar")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx    = harness.context();
    auto& layout = harness.editor().layout;
    auto& vis    = harness.editor().panel_visibility;

    CHECK_EQ(ctx.services.try_get<EditorLayout*>(), &layout);
    CHECK_EQ(layout.get_active_preset(), EditorLayoutPreset::DEFAULT);
    CHECK_FALSE(layout.is_left_collapsed());
    CHECK_FALSE(layout.is_right_collapsed());
    CHECK_FALSE(layout.is_bottom_collapsed());

    // 1. Named workspace layout presets
    CHECK(ui::command::execute("window.preset.lookdev"));
    CHECK_EQ(layout.get_active_preset(), EditorLayoutPreset::LOOKDEV);
    CHECK(vis.show_environment);
    CHECK_FALSE(vis.show_console);
    CHECK(layout.get_workspace_layout().right >= 0.28f);
    REQUIRE(harness.step(2));

    CHECK(ui::command::execute("window.preset.profiling"));
    CHECK_EQ(layout.get_active_preset(), EditorLayoutPreset::PROFILING);
    CHECK(vis.show_console);
    CHECK_FALSE(vis.show_assets);
    CHECK(layout.get_workspace_layout().bottom >= 0.35f);
    REQUIRE(harness.step(2));

    CHECK(ui::command::execute("window.preset.wide_viewport"));
    CHECK_EQ(layout.get_active_preset(), EditorLayoutPreset::WIDE_VIEWPORT);
    CHECK(vis.show_scene);
    CHECK_FALSE(vis.show_hierarchy);
    CHECK_FALSE(vis.show_inspector);
    CHECK(layout.is_left_collapsed());
    CHECK(layout.is_right_collapsed());
    CHECK(layout.is_bottom_collapsed());
    REQUIRE(harness.step(2));

    CHECK(ui::command::execute("window.preset.default"));
    CHECK_EQ(layout.get_active_preset(), EditorLayoutPreset::DEFAULT);
    CHECK(vis.show_hierarchy);
    CHECK(vis.show_inspector);
    CHECK(vis.show_environment);
    CHECK(vis.show_assets);
    CHECK(vis.show_console);
    REQUIRE(harness.step(2));

    // 2. Collapsible left / right / bottom sidebars via commands
    CHECK(ui::command::execute("window.toggle_left_sidebar"));
    CHECK(layout.is_left_collapsed());
    CHECK_FALSE(vis.show_hierarchy);
    CHECK(ui::command::execute("window.toggle_left_sidebar"));
    CHECK_FALSE(layout.is_left_collapsed());
    CHECK(vis.show_hierarchy);

    CHECK(ui::command::execute("window.toggle_bottom_panel"));
    CHECK(layout.is_bottom_collapsed());
    CHECK_FALSE(vis.show_console);
    REQUIRE(harness.step(2));

    // 3. Status bar telemetry snapshot & clickable console error/warning badge
    auto& console = get_console_sink()->get_console();
    console.clear();
    auto logger = create_logger("StatusBarTest", LogLevel::trace);
    logger->warn("status-bar-warning-1");
    logger->warn("status-bar-warning-2");
    logger->error("status-bar-error-1");

    Entity cube = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE);
    REQUIRE((cube != entt::null));
    REQUIRE(harness.step(2));

    EditorStatusSnapshot status = layout.collect_status(ctx);
    CHECK_FALSE(status.rhi_backend.empty());
    CHECK_FALSE(status.renderer_name.empty());
    CHECK(status.fps > 0.0f);
    CHECK(status.frame_time_ms > 0.0f);
    CHECK_EQ(status.selection_count, 1u);
    CHECK(status.scene_dirty);
    CHECK(status.error_count >= 1u);
    CHECK(status.warning_count >= 2u);

    // opening console from status bar expands collapsed bottom panel and shows Console
    layout.open_console_from_status(ctx);
    CHECK_FALSE(layout.is_bottom_collapsed());
    CHECK(vis.show_console);
    REQUIRE(harness.step(2));
}
