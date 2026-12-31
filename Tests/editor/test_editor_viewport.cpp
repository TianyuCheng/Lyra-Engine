#include <doctest/doctest.h>

#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"

using namespace lyra;
using namespace lyra::testing;

static void place_camera_at_origin_z(World& world, float z)
{
    auto cam_view = world.registry.view<Camera, TransformLocal>();
    REQUIRE(cam_view.begin() != cam_view.end());
    auto& cam_xform    = cam_view.get<TransformLocal>(*cam_view.begin());
    cam_xform.position = Vector3(0.0f, 0.0f, z);
    cam_xform.rotation = Quaternion(1.0f, 0.0f, 0.0f, 0.0f);
    cam_xform.flags.set(TransformFlag::LOCAL_DIRTY);
}

TEST_CASE("editor::viewport::ray_picking_depth_lights_and_clear")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();
    place_camera_at_origin_z(world, 6.0f);

    // spawn two overlapping cubes along -Z: near at z=1, far at z=-2
    SpawnParams far_params{};
    far_params.name     = "FarCube";
    far_params.position = Vector3(0.0f, 0.0f, -2.0f);
    auto far_cube       = harness.scene_manager().spawn_cube(far_params);

    SpawnParams near_params{};
    near_params.name     = "NearCube";
    near_params.position = Vector3(0.0f, 0.0f, 1.0f);
    auto near_cube       = harness.scene_manager().spawn_cube(near_params);

    REQUIRE((far_cube.entity != entt::null));
    REQUIRE((near_cube.entity != entt::null));
    REQUIRE(harness.step(3));

    // 1. clicking center picks the nearer cube
    Vector2 center = harness.scene_canvas_center();
    harness.click_at(center, MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == near_cube.entity));

    // 2. clicking empty corner of the canvas clears selection
    const auto& canvas = harness.editor().scene.get_canvas();
    Vector2     corner = canvas.get_screen_pos() + Vector2(12.0f, 12.0f);
    harness.click_at(corner, MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == entt::null));

    // 3. remove cubes and spawn a PointLight in front of origin -> light proxy bounds are pickable
    world.destroy_tree(near_cube);
    world.destroy_tree(far_cube);
    auto light = world.create("PickableLight");
    world.add_component<PointLight>(light);
    auto& light_xform    = world.get_component<TransformLocal>(light);
    light_xform.position = Vector3(0.0f, 0.0f, 2.0f);
    light_xform.flags.set(TransformFlag::LOCAL_DIRTY);
    REQUIRE(harness.step(3));

    harness.click_at(center, MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == light));
}

TEST_CASE("editor::viewport::gizmo_lock_and_input_priority")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto&   scene_view = harness.editor().scene;
    Vector2 center     = harness.scene_canvas_center();

    // inject controllable gizmo capture queries
    bool fake_hovered = false;
    bool fake_using   = false;
    scene_view.set_gizmo_hover_query([&]() {
        return fake_hovered;
    });
    scene_view.set_gizmo_using_query([&]() {
        return fake_using;
    });

    harness.move_mouse(center);
    REQUIRE(harness.step(2));
    CHECK(scene_view.is_canvas_hovered());
    CHECK(scene_view.is_mouse_nav_active());

    // 1. hovering gizmo + pressing LMB locks overlay and blocks mouse nav & RMB capture
    fake_hovered = true;
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::LEFT, ButtonState::ON);
    REQUIRE(harness.step(1));

    CHECK(scene_view.is_overlay_locked());
    CHECK(scene_view.is_overlay_interacting());
    CHECK_FALSE(scene_view.is_mouse_nav_active());

    // RMB while overlay is locked must NOT enter camera capture
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::ON);
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_camera_capturing());
    CHECK_EQ(harness.window().get_cursor_mode(), CursorMode::NORMAL);

    // releasing LMB and RMB clears lock
    fake_hovered = false;
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::OFF);
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::LEFT, ButtonState::OFF);
    REQUIRE(harness.step(2));
    CHECK_FALSE(scene_view.is_overlay_locked());
    CHECK_FALSE(scene_view.is_overlay_interacting());

    // 2. shortcuts are suppressed during active RMB camera capture
    scene_view.set_gizmo_operation(ui::gizmo::Operation::Translate);
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::ON);
    REQUIRE(harness.step(1));
    REQUIRE(scene_view.is_camera_capturing());

    harness.press_key(KeyButton::R);
    CHECK_EQ(scene_view.get_gizmo_operation(), ui::gizmo::Operation::Translate);

    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::OFF);
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_camera_capturing());
}

TEST_CASE("editor::viewport::mmb_drag_and_play_keyboard_nav")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto&   scene_view = harness.editor().scene;
    Vector2 center     = harness.scene_canvas_center();

    harness.move_mouse(center);
    REQUIRE(harness.step(2));

    // MMB drag retains viewport dragging even after cursor leaves canvas, without locking cursor
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::MIDDLE, ButtonState::ON);
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_viewport_dragging());
    CHECK(scene_view.is_mouse_nav_active());
    CHECK_FALSE(scene_view.is_camera_capturing());
    CHECK_EQ(harness.window().get_cursor_mode(), CursorMode::NORMAL);

    harness.move_mouse(Vector2(2.0f, 2.0f));
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_viewport_dragging());
    CHECK(scene_view.is_mouse_nav_active());

    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::MIDDLE, ButtonState::OFF);
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_viewport_dragging());

    // simulation state (Play vs Paused/Edit) controls keyboard_nav_active when not capturing camera
    auto scripting = harness.context().services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    scripting->set_simulation_state(SimulationState::PAUSED);
    harness.frame_time().paused = true;
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_keyboard_nav_active());

    scripting->set_simulation_state(SimulationState::PLAY);
    harness.frame_time().paused = false;
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_keyboard_nav_active());

    scripting->set_simulation_state(SimulationState::EDIT);
    REQUIRE(harness.step(1));
    CHECK_FALSE(scene_view.is_keyboard_nav_active());
}
