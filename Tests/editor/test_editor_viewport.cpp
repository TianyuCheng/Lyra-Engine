#include <doctest/doctest.h>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/resource.h>
#endif

#include <Lyra/Components.hpp>

#include "TargetLink.h"
#include "EditorTestHarness.h"

using namespace lyra;
using namespace lyra::testing;

static void place_camera_at_origin_z(EditorTestHarness& harness, float z)
{
    auto& scene_view = harness.editor().scene;
    scene_view.set_preview_camera(entt::null);
    scene_view.get_editor_camera().set_pose(Vector3(0.0f, 0.0f, z), 0.0f, 0.0f);
}

static Entity find_entity_by_name(const World& world, StringView name)
{
    auto view = world.registry.view<NodeName>();
    for (Entity e : view) {
        if (view.get<NodeName>(e).name == name) {
            return e;
        }
    }
    return entt::null;
}

TEST_CASE("editor::viewport::ray_picking_depth_lights_and_clear")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();
    place_camera_at_origin_z(harness, 6.0f);

    // spawn two overlapping cubes along -Z: both in front of the default light proxy at the origin
    SpawnParams far_params{};
    far_params.name     = "FarCube";
    far_params.position = Vector3(0.0f, 0.0f, 0.5f);
    auto far_cube       = harness.scene_manager().spawn_cube(far_params);

    SpawnParams near_params{};
    near_params.name     = "NearCube";
    near_params.position = Vector3(0.0f, 0.0f, 2.0f);
    auto near_cube       = harness.scene_manager().spawn_cube(near_params);

    REQUIRE((far_cube.entity != entt::null));
    REQUIRE((near_cube.entity != entt::null));
    REQUIRE(harness.step(3));

    // 1. clicking center picks the nearer cube
    Vector2 center = harness.scene_canvas_center();
    harness.click_at(center, MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == near_cube.entity));

    // Clear the near cube's transform gizmo before clicking through it.
    select_entity(harness.context(), entt::null);
    world.registry.emplace<Disabled<Mesh>>(near_cube.entity);
    REQUIRE(harness.step(2));
    harness.click_at(center, MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.selection().node.entity, far_cube.entity);
    world.registry.remove<Disabled<Mesh>>(near_cube.entity);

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

TEST_CASE("editor::viewport::dedicated_editor_camera_and_selector")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world      = harness.world();
    auto& scene_view = harness.editor().scene;
    auto& ctx        = harness.context();

    auto cam_view = world.registry.view<Camera, TransformLocal, TransformWorld>();
    REQUIRE(cam_view.begin() != cam_view.end());
    Entity  scene_cam         = *cam_view.begin();
    Vector3 initial_scene_pos = cam_view.get<TransformLocal>(scene_cam).position;

    // 1. edit mode defaults to dedicated EditorCamera
    CHECK(scene_view.is_using_editor_camera(ctx));
    Camera    resolved_cam{};
    Matrix4x4 resolved_world(1.0f);
    Entity    resolved_ent = scene_cam;
    REQUIRE(scene_view.resolve_active_camera(ctx, resolved_cam, resolved_world, &resolved_ent));
    CHECK((resolved_ent == entt::null));

    // 2. moving / flying EditorCamera does NOT mutate scene Camera entity or dirty the scene
    harness.scene_manager().set_dirty(false);
    Vector3 target_editor_pos(15.0f, 7.0f, -12.0f);
    scene_view.get_editor_camera().set_pose(target_editor_pos, 45.0f, -20.0f);

    // simulate RMB capture + W movement over the canvas
    Vector2 center = harness.scene_canvas_center();
    harness.move_mouse(center);
    REQUIRE(harness.step(1));
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::ON);
    mockwindow::push_key(harness.window_handle(), KeyButton::W, ButtonState::ON);
    REQUIRE(harness.step(3));
    mockwindow::push_key(harness.window_handle(), KeyButton::W, ButtonState::OFF);
    mockwindow::push_mouse_button(harness.window_handle(), MouseButton::RIGHT, ButtonState::OFF);
    REQUIRE(harness.step(1));

    CHECK(glm::length(scene_view.get_editor_camera().position - target_editor_pos) > 1e-4f);
    CHECK(glm::dot(scene_view.get_editor_camera().position - target_editor_pos, scene_view.get_editor_camera().forward()) > 0.0f);
    CHECK(glm::length(world.registry.get<TransformLocal>(scene_cam).position - initial_scene_pos) < 1e-4f);
    CHECK_FALSE(harness.scene_manager().is_dirty());

    // 3. camera selector switches active viewport camera to scene camera and back
    scene_view.set_preview_camera(scene_cam);
    CHECK_FALSE(scene_view.is_using_editor_camera(ctx));
    REQUIRE(scene_view.resolve_active_camera(ctx, resolved_cam, resolved_world, &resolved_ent));
    CHECK((resolved_ent == scene_cam));

    scene_view.set_preview_camera(entt::null);
    CHECK(scene_view.is_using_editor_camera(ctx));
    REQUIRE(scene_view.resolve_active_camera(ctx, resolved_cam, resolved_world, &resolved_ent));
    CHECK((resolved_ent == entt::null));

    // 4. deleting a previewed scene camera falls back gracefully to EditorCamera
    Entity temp_cam = create_camera_entity(ctx);
    REQUIRE((temp_cam != entt::null));
    REQUIRE(harness.step(2));
    scene_view.set_preview_camera(temp_cam);
    CHECK_FALSE(scene_view.is_using_editor_camera(ctx));

    world.destroy_tree(SceneNode(temp_cam));
    REQUIRE(harness.step(2));
    CHECK(scene_view.is_using_editor_camera(ctx));
    CHECK((scene_view.get_preview_camera() == entt::null));
}

TEST_CASE("editor::viewport::focus_and_align_camera_commands")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world      = harness.world();
    auto& scene_view = harness.editor().scene;
    auto& ctx        = harness.context();
    auto& truth      = harness.editor().session.truth;

    auto cam_view = world.registry.view<Camera, TransformLocal, TransformWorld>();
    REQUIRE(cam_view.begin() != cam_view.end());
    Entity  scene_cam    = *cam_view.begin();
    Vector3 orig_cam_pos = cam_view.get<TransformLocal>(scene_cam).position;

    SpawnParams cube_params{};
    cube_params.name     = "FocusTarget";
    cube_params.position = Vector3(12.0f, 4.0f, -6.0f);
    auto cube            = harness.scene_manager().spawn_cube(cube_params);
    REQUIRE((cube.entity != entt::null));
    REQUIRE(harness.step(2));

    // 1. Focus Selected via 'F' shortcut frames the selected cube without moving scene Camera
    scene_view.get_editor_camera().set_pose(Vector3(0.0f, 0.0f, 10.0f), 0.0f, 0.0f);
    select_entity(ctx, cube.entity);
    harness.move_mouse(harness.scene_canvas_center());
    REQUIRE(harness.step(1));

    harness.press_key(KeyButton::F);
    REQUIRE(harness.step(1));

    const auto& ed_cam    = scene_view.get_editor_camera();
    Vector3     to_target = glm::normalize(cube_params.position - ed_cam.position);
    float       aim_dot   = glm::dot(ed_cam.forward(), to_target);
    float       cam_dist  = glm::length(cube_params.position - ed_cam.position);
    CHECK(aim_dot > 0.99f);
    CHECK(cam_dist >= 2.0f);
    CHECK(cam_dist <= 10.0f);
    CHECK(glm::length(world.registry.get<TransformLocal>(scene_cam).position - orig_cam_pos) < 1e-4f);

    // 2. Align Camera to View copies EditorCamera pose to scene camera and is undoable
    harness.scene_manager().set_dirty(false);
    Vector3 aligned_pos(5.0f, 2.5f, 9.0f);
    scene_view.get_editor_camera().set_pose(aligned_pos, 30.0f, -15.0f);
    select_entity(ctx, scene_cam);
    ui::command::execute("view.align_camera_to_view");
    REQUIRE(harness.step(2));

    CHECK(glm::length(world.registry.get<TransformLocal>(scene_cam).position - aligned_pos) < 1e-3f);
    CHECK(harness.scene_manager().is_dirty());
    REQUIRE(truth.can_undo());
    CHECK(truth.undo(ctx));
    REQUIRE(harness.step(1));
    CHECK(glm::length(world.registry.get<TransformLocal>(scene_cam).position - orig_cam_pos) < 1e-3f);

    // 3. Align View to Selected snaps EditorCamera to selected entity and resets preview camera
    scene_view.set_preview_camera(scene_cam);
    select_entity(ctx, cube.entity);
    ui::command::execute("view.align_view_to_selected");
    REQUIRE(harness.step(1));

    CHECK((scene_view.get_preview_camera() == entt::null));
    CHECK(glm::length(scene_view.get_editor_camera().position - cube_params.position) < 1e-3f);
}

TEST_CASE("editor::viewport::play_mode_snapshot_restore_and_step_frame")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world      = harness.world();
    auto& scene_view = harness.editor().scene;
    auto& ctx        = harness.context();
    auto& truth      = harness.editor().session.truth;
    auto  scripting  = ctx.services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    // create two entities before Play and record an undoable transform edit on Hero
    Entity hero = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE);
    REQUIRE((hero != entt::null));
    world.set_name(SceneNode(hero), "Hero");
    Vector3 initial_hero_pos = world.registry.get<TransformLocal>(hero).position;

    truth.begin_modify(world, hero, "Move Hero");
    auto& hero_xform    = world.registry.get<TransformLocal>(hero);
    hero_xform.position = Vector3(1.0f, 2.0f, 3.0f);
    hero_xform.flags.set(TransformFlag::LOCAL_DIRTY);
    truth.end_modify(world, hero);

    Entity target = create_primitive_entity(ctx, PrimitiveMeshKind::SPHERE);
    REQUIRE((target != entt::null));
    world.set_name(SceneNode(target), "Target");

    REQUIRE(harness.step(2));
    select_entity(ctx, hero);
    harness.scene_manager().set_dirty(false);

    // 1. Start Play Mode -> captures snapshot
    REQUIRE(scene_view.start_play_mode(ctx));
    CHECK(scene_view.has_play_snapshot());
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PLAY);
    REQUIRE(harness.step(2));

    // mutate scene during Play: move Hero, destroy Target, spawn parented & rootless runtime entities
    hero_xform.position = Vector3(99.0f, 88.0f, 77.0f);
    hero_xform.flags.set(TransformFlag::LOCAL_DIRTY);
    world.destroy_tree(SceneNode(target));

    SpawnParams bullet_params{};
    bullet_params.name     = "RuntimeBullet";
    bullet_params.position = Vector3(4.0f, 0.0f, 0.0f);
    (void)harness.scene_manager().spawn_cube(bullet_params);
    Entity orphan_fx = world.create("RuntimeOrphanFX");
    REQUIRE((orphan_fx != entt::null));
    REQUIRE(harness.step(1));

    // 2. Pause -> time freezes; Step Frame advances exactly 1 frame and returns to PAUSED
    REQUIRE(scene_view.pause_play_mode(ctx));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PAUSED);
    CHECK(harness.frame_time().paused);

    float paused_time = harness.frame_time().total_time;
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.frame_time().total_time, doctest::Approx(paused_time));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PAUSED);

    REQUIRE(scene_view.step_play_frame(ctx));
    REQUIRE(harness.step(1));
    CHECK(harness.frame_time().total_time > paused_time);
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PAUSED);
    CHECK(harness.frame_time().paused);

    float post_step_time = harness.frame_time().total_time;
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.frame_time().total_time, doctest::Approx(post_step_time));

    // 3. Stop Play Mode -> restores exact pre-Play scene, dirty flag, selection, and EditorTruth identity
    REQUIRE(scene_view.stop_play_mode(ctx));
    CHECK_FALSE(scene_view.has_play_snapshot());
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::EDIT);
    REQUIRE(harness.step(1));

    Entity restored_hero   = find_entity_by_name(world, "Hero");
    Entity restored_target = find_entity_by_name(world, "Target");
    CHECK((restored_hero != entt::null));
    CHECK((restored_target != entt::null));
    CHECK((find_entity_by_name(world, "RuntimeBullet") == entt::null));
    CHECK((find_entity_by_name(world, "RuntimeOrphanFX") == entt::null));
    CHECK(glm::length(world.registry.get<TransformLocal>(restored_hero).position - Vector3(1.0f, 2.0f, 3.0f)) < 1e-4f);
    CHECK((harness.selection().node.entity == restored_hero));
    CHECK_FALSE(harness.scene_manager().is_dirty());

    // verify pre-Play undo stack still targets the rebound Hero entity
    REQUIRE(truth.can_undo());
    CHECK(truth.undo(ctx)); // undoes Create Target
    REQUIRE(truth.can_undo());
    CHECK(truth.undo(ctx)); // undoes Move Hero -> restores initial_hero_pos
    REQUIRE(harness.step(1));
    CHECK(glm::length(world.registry.get<TransformLocal>(restored_hero).position - initial_hero_pos) < 1e-4f);
}

TEST_CASE("editor::viewport::snap_overlays_ortho_and_marquee_selection")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& scene_view = harness.editor().scene;

    // 1. Snap settings + temporary hold-Ctrl snap inversion
    scene_view.get_snap_settings().snap_enabled     = false;
    scene_view.get_snap_settings().translation_snap = Vector3(0.5f);
    scene_view.get_snap_settings().rotation_snap    = 30.0f;
    scene_view.get_snap_settings().scale_snap       = 0.25f;
    CHECK_FALSE(scene_view.is_snap_effective());

    mockwindow::push_key(harness.window_handle(), KeyButton::CTRL, ButtonState::ON);
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_snap_effective());

    scene_view.get_snap_settings().snap_enabled = true;
    CHECK_FALSE(scene_view.is_snap_effective()); // Ctrl temporarily disables snap when snap_enabled is true

    mockwindow::push_key(harness.window_handle(), KeyButton::CTRL, ButtonState::OFF);
    REQUIRE(harness.step(1));
    CHECK(scene_view.is_snap_effective());

    // 2. Overlay toggles (Grid, Selection Bounds, Entity Icons) & Orthographic projection toggle
    scene_view.get_overlay_settings().show_grid             = false;
    scene_view.get_overlay_settings().show_selection_bounds = true;
    scene_view.get_overlay_settings().show_entity_icons     = true;
    scene_view.get_editor_camera().camera.type              = ProjectionType::ORTHOGRAPHIC;
    scene_view.get_editor_camera().move_speed               = 25.0f;
    REQUIRE(harness.step(2));

    scene_view.get_overlay_settings().show_grid = true;
    scene_view.get_editor_camera().camera.type  = ProjectionType::PERSPECTIVE;
    place_camera_at_origin_z(harness, 8.0f);

    // 3. Viewport marquee box selection selects multiple cubes in one drag
    SpawnParams left_params{};
    left_params.name     = "MarqueeLeft";
    left_params.position = Vector3(-1.2f, 0.0f, 0.0f);
    auto left_cube       = harness.scene_manager().spawn_cube(left_params);

    SpawnParams right_params{};
    right_params.name     = "MarqueeRight";
    right_params.position = Vector3(1.2f, 0.0f, 0.0f);
    auto right_cube       = harness.scene_manager().spawn_cube(right_params);

    REQUIRE((left_cube.entity != entt::null));
    REQUIRE((right_cube.entity != entt::null));
    REQUIRE(harness.step(3));

    const auto& canvas = scene_view.get_canvas();
    Vector2     cmin   = canvas.get_screen_pos();
    Vector2     cext   = canvas.get_extent();
    Vector2     from   = cmin + Vector2(cext.x * 0.15f, cext.y * 0.15f);
    Vector2     to     = cmin + Vector2(cext.x * 0.85f, cext.y * 0.85f);

    harness.drag(from, to, MouseButton::LEFT, 4);
    REQUIRE(harness.step(2));

    CHECK(harness.selection().contains(left_cube.entity));
    CHECK(harness.selection().contains(right_cube.entity));
    CHECK_FALSE(scene_view.is_marquee_selecting());
}

TEST_CASE("editor::viewport::play_mode_save_guard_and_additive_scene_ownership")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx        = harness.context();
    auto& world      = harness.world();
    auto& sm         = harness.scene_manager();
    auto& scene_view = harness.editor().scene;
    auto  scripting  = ctx.services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    // 1. Save a base scene and an additive scene to disk
    Entity hero = create_empty_entity(ctx);
    world.set_name(SceneNode(hero), "BaseHero");
    world.get_component<TransformLocal>(hero).position = Vector3(1.0f, 2.0f, 3.0f);
    REQUIRE(sm.save(Path("app://PlayBase.scene")).has_value());

    REQUIRE(sm.create("AdditiveProps", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
    Entity add_prop = create_empty_entity(ctx);
    world.set_name(SceneNode(add_prop), "AdditiveProp");
    REQUIRE(sm.save(Path("app://PlayAdditive.scene")).has_value());

    // Load base scene SINGLE, then load additive scene ADDITIVE
    REQUIRE(sm.load(Path("app://PlayBase.scene"), LoadMode::SINGLE).has_value());
    auto add_id_res = sm.load(Path("app://PlayAdditive.scene"), LoadMode::ADDITIVE);
    REQUIRE(add_id_res.has_value());
    SceneInstanceID add_id = *add_id_res;
    REQUIRE(harness.step(2));

    // Also create a DontDestroyOnLoad persistent entity
    Entity persistent = world.create("PersistentSystem");
    world.registry.emplace<DontDestroyOnLoad>(persistent);

    auto save_cmd    = ui::command::get_command("scene.save");
    auto save_as_cmd = ui::command::get_command("scene.save_as");
    REQUIRE(save_cmd != nullptr);
    REQUIRE(save_as_cmd != nullptr);
    CHECK(save_cmd->is_enabled());
    CHECK(save_as_cmd->is_enabled());

    // 2. Enter Play mode: Save & Save As must be disabled (C4)
    REQUIRE(scene_view.start_play_mode(ctx));
    REQUIRE(harness.step(1));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PLAY);
    CHECK_FALSE(save_cmd->is_enabled());
    CHECK_FALSE(save_as_cmd->is_enabled());

    // Mutate live world during Play (including spawning a runtime entity)
    Entity runtime_bullet = world.create("RuntimeBullet");
    REQUIRE((runtime_bullet != entt::null));

    // Pause still keeps Save disabled
    REQUIRE(scene_view.pause_play_mode(ctx));
    CHECK_FALSE(save_cmd->is_enabled());
    CHECK_FALSE(save_as_cmd->is_enabled());

    // 3. Stop Play mode: restores world, preserves persistent entity, and rebinds additive SceneInstance::root (C5)
    REQUIRE(scene_view.stop_play_mode(ctx));
    REQUIRE(harness.step(2));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::EDIT);
    CHECK(save_cmd->is_enabled());
    CHECK(world.registry.valid(persistent));

    const SceneInstance* add_inst = sm.get_instance(add_id);
    REQUIRE(add_inst != nullptr);
    CHECK(world.registry.valid(add_inst->root.entity));

    // Unloading the additive instance after Stop must cleanly remove its restored hierarchy
    REQUIRE(sm.unload(add_id).has_value());
    bool found_additive_prop = false;
    for (auto e : world.registry.view<NodeName>()) {
        if (world.get_component<NodeName>(e).name == "AdditiveProp") {
            found_additive_prop = true;
        }
    }
    CHECK_FALSE(found_additive_prop);

    // 4. Opening another scene during Play cleanly terminates simulation back to EDIT (C4)
    REQUIRE(scene_view.start_play_mode(ctx));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::PLAY);
    harness.dialogs().push_confirm(true);
    CHECK(open_scene_with_confirm(ctx, Path("app://PlayBase.scene")));
    REQUIRE(harness.step(2));
    CHECK_EQ(scripting->get_simulation_state(), SimulationState::EDIT);
    CHECK_FALSE(scene_view.has_play_snapshot());
}

TEST_CASE("editor::viewport::play_mode_additive_guard_and_repeated_cycles_hierarchy_integrity")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx        = harness.context();
    auto& world      = harness.world();
    auto& sm         = harness.scene_manager();
    auto& tree       = *ctx.services.get<SceneTree*>();
    auto& scene_view = harness.editor().scene;
    auto  scripting  = ctx.services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    // Prepare a base scene and an extra additive scene on disk
    Entity hero = create_empty_entity(ctx);
    world.set_name(SceneNode(hero), "CycleHero");
    Entity prop = create_empty_entity(ctx);
    world.set_name(SceneNode(prop), "CycleProp");
    REQUIRE(sm.save(Path("app://CycleBase.scene")).has_value());

    REQUIRE(sm.create("RuntimeAdditive", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
    Entity extra_ent = create_empty_entity(ctx);
    world.set_name(SceneNode(extra_ent), "RuntimeAdditiveEntity");
    REQUIRE(sm.save(Path("app://RuntimeAdditive.scene")).has_value());

    REQUIRE(sm.load(Path("app://CycleBase.scene"), LoadMode::SINGLE).has_value());
    REQUIRE(harness.step(2));

    auto load_additive_cmd = ui::command::get_command("scene.load_additive");
    REQUIRE(load_additive_cmd != nullptr);
    CHECK(load_additive_cmd->is_enabled());

    // 1. R2 regression: scene.load_additive is disabled during Play/Pause, AND programmatic additive loads during Play are cleaned up on Stop
    REQUIRE(scene_view.start_play_mode(ctx));
    CHECK_FALSE(load_additive_cmd->is_enabled());
    REQUIRE(scene_view.pause_play_mode(ctx));
    CHECK_FALSE(load_additive_cmd->is_enabled());
    REQUIRE(scene_view.start_play_mode(ctx));

    auto runtime_add_res = sm.load(Path("app://RuntimeAdditive.scene"), LoadMode::ADDITIVE);
    REQUIRE(runtime_add_res.has_value());
    SceneInstanceID runtime_add_id = *runtime_add_res;
    CHECK(sm.get_instance(runtime_add_id) != nullptr);
    CHECK((find_entity_by_name(world, "RuntimeAdditiveEntity") != entt::null));

    REQUIRE(scene_view.stop_play_mode(ctx));
    REQUIRE(harness.step(2));
    CHECK(load_additive_cmd->is_enabled());
    CHECK_EQ(sm.get_instance(runtime_add_id), nullptr);
    CHECK((find_entity_by_name(world, "RuntimeAdditiveEntity") == entt::null));
    for (const auto& inst : sm.get_instances()) {
        CHECK(world.registry.valid(inst.root.entity));
    }

    // 2. R3 regression: 20 repeated Play/Stop cycles must NOT accumulate stale handles in active root Children::nodes
    auto collect_children = [&](Entity parent) -> Vector<Entity> {
        Vector<Entity> out;
        if (auto ch = world.registry.try_get<Children>(parent)) {
            for (auto n : ch->nodes) {
                out.push_back(n.entity);
            }
        }
        return out;
    };
    auto collect_tree_children = [&](Entity parent) -> Vector<Entity> {
        Vector<Entity> out;
        auto           idx = tree.find_node(parent);
        REQUIRE_NE(idx, SceneTree::INVALID_NODE);
        for (auto ci = tree.at(idx).first_child; ci != SceneTree::INVALID_NODE; ci = tree.at(ci).next_sibling) {
            out.push_back(tree.at(ci).entity);
        }
        return out;
    };
    auto collect_child_names = [&](const Vector<Entity>& list) -> Vector<String> {
        Vector<String> names;
        names.reserve(list.size());
        for (Entity e : list) {
            REQUIRE(world.registry.valid(e));
            names.push_back(world.get_component<NodeName>(e).name);
        }
        return names;
    };

    Entity         active_root   = sm.get_active()->root.entity;
    Vector<Entity> base_children = collect_children(active_root);
    Vector<String> base_names    = collect_child_names(base_children);
    REQUIRE_FALSE(base_children.empty());

    for (int cycle = 0; cycle < 20; ++cycle) {
        REQUIRE(scene_view.start_play_mode(ctx));
        // Mutate world during each cycle (spawn & destroy under active root)
        Entity temp = world.create("TempPlayEntity");
        world.add_child(SceneNode(active_root), SceneNode(temp));
        if (Entity found_prop = find_entity_by_name(world, "CycleProp"); found_prop != entt::null) {
            world.destroy_tree(SceneNode(found_prop));
        }
        REQUIRE(scene_view.stop_play_mode(ctx));

        Vector<Entity> after_children = collect_children(active_root);
        Vector<Entity> after_tree     = collect_tree_children(active_root);
        REQUIRE_EQ(after_children.size(), base_children.size());
        CHECK_EQ(after_tree, after_children);
        CHECK_EQ(collect_child_names(after_children), base_names);
    }
}

TEST_CASE("editor::play_session::ownership_interleaved_additive_root_edits_and_entity_remapping")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx     = harness.context();
    auto& world   = harness.world();
    auto& sm      = harness.scene_manager();
    auto& session = harness.editor().session.play_session;
    REQUIRE_EQ(ctx.services.try_get<PlaySession*>(), &session);

    // Build two additive scene files on disk
    REQUIRE(sm.create("InterleavedAdd", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
    Entity inter_child = create_empty_entity(ctx);
    world.set_name(SceneNode(inter_child), "InterleavedChild");
    REQUIRE(sm.save(Path("app://InterleavedAdd.scene")).has_value());

    REQUIRE(sm.create("NestedAdd", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
    Entity nested_child = create_empty_entity(ctx);
    world.set_name(SceneNode(nested_child), "NestedAdditiveChild");
    REQUIRE(sm.save(Path("app://NestedAdd.scene")).has_value());

    // Build base scene: active_root has [SibBefore, InterleavedAddRoot, SibAfter] and NestedAddRoot under SibBefore
    REQUIRE(sm.create("PlaySessionBase", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
    Entity active_root                                        = sm.get_active()->root.entity;
    world.get_component<TransformLocal>(active_root).position = Vector3(1.0f, 2.0f, 3.0f);

    Entity sib_before = create_empty_entity(ctx, SceneNode(active_root));
    world.set_name(SceneNode(sib_before), "SibBefore");

    auto inter_id_res = sm.load(Path("app://InterleavedAdd.scene"), LoadMode::ADDITIVE);
    REQUIRE(inter_id_res.has_value());
    SceneInstanceID inter_id = *inter_id_res;

    Entity sib_after = create_empty_entity(ctx, SceneNode(active_root));
    world.set_name(SceneNode(sib_after), "SibAfter");

    // Load second additive scene NESTED under SibBefore (must NOT be captured twice, B5)
    auto nested_id_res = sm.load(Path("app://NestedAdd.scene"), LoadMode::ADDITIVE);
    REQUIRE(nested_id_res.has_value());
    SceneInstanceID nested_id   = *nested_id_res;
    Entity          nested_root = sm.get_instance(nested_id)->root.entity;
    world.reparent(SceneNode(nested_root), SceneNode(sib_before));
    REQUIRE(harness.step(2));

    world.registry.emplace<TargetLink>(sib_before, TargetLink{.target = sib_after});
    Entity persistent = world.create("Persistent");
    world.registry.emplace<DontDestroyOnLoad>(persistent);
    world.add_child(SceneNode(active_root), SceneNode(persistent));
    Entity last = world.create("Last");
    world.add_child(SceneNode(active_root), SceneNode(last));
    Entity nested = world.create("NestedPersistent");
    world.registry.emplace<DontDestroyOnLoad>(nested);
    world.add_child(SceneNode(sib_before), SceneNode(nested));
    world.add_child(SceneNode(nested), SceneNode(world.create("FirstChild")));
    Entity persistent_child = world.create("PersistentChild");
    world.add_child(SceneNode(nested), SceneNode(persistent_child));
    world.registry.emplace<TargetLink>(persistent_child, TargetLink{.target = sib_after});

    // Run 3 Play/Stop cycles verifying active-root edits, interleaved order, nested additive uniqueness, removed additive restoration, and entity remapping
    for (int cycle = 0; cycle < 3; ++cycle) {
        REQUIRE(session.start(ctx));
        CHECK_GE(session.get_last_start_ms(), 0.0);

        world.destroy_tree(world.get_component<Children>(nested).nodes[0]);
        // Mutate active_root itself + unload InterleavedAdd during Play!
        world.get_component<TransformLocal>(active_root).position = Vector3(99.0f, 99.0f, 99.0f);
        REQUIRE(sm.unload(inter_id).has_value());
        CHECK_EQ(sm.get_instance(inter_id), nullptr);

        REQUIRE(session.stop(ctx));
        CHECK_GE(session.get_last_stop_ms(), 0.0);
        REQUIRE(harness.step(1));

        // 1. Active root position restored
        CHECK(glm::length(world.get_component<TransformLocal>(active_root).position - Vector3(1.0f, 2.0f, 3.0f)) < 1e-4f);

        // 2. Removed additive instance restored in SceneManager AND keeps exact interleaved sibling index 1
        const SceneInstance* r_inter = sm.get_instance(inter_id);
        REQUIRE(r_inter != nullptr);
        CHECK(world.registry.valid(r_inter->root.entity));

        const auto& root_kids = world.get_component<Children>(active_root).nodes;
        REQUIRE_EQ(root_kids.size(), 5u);
        CHECK_EQ(root_kids[3].entity, persistent);
        CHECK_EQ(world.get_component<NodeName>(root_kids[4].entity).name, "Last");
        REQUIRE(world.registry.valid(nested));
        REQUIRE(world.registry.valid(persistent_child));
        const auto& retained = world.get_component<Children>(nested).nodes;
        REQUIRE_EQ(retained.size(), 2u);
        CHECK_EQ(world.get_component<NodeName>(retained[0].entity).name, "FirstChild");
        CHECK_EQ(retained[1].entity, persistent_child);
        CHECK_EQ(world.get_component<TargetLink>(persistent_child).target, root_kids[2].entity);
        CHECK_EQ(world.get_component<Parent>(nested).node.entity, root_kids[0].entity);
        CHECK_EQ(world.get_component<NodeName>(root_kids[0].entity).name, "SibBefore");
        CHECK_EQ(root_kids[1].entity, r_inter->root.entity);
        CHECK_EQ(world.get_component<NodeName>(root_kids[2].entity).name, "SibAfter");

        // 3. Nested additive root captured ONCE (not duplicated) and remains parented under SibBefore
        const SceneInstance* r_nested = sm.get_instance(nested_id);
        REQUIRE(r_nested != nullptr);
        CHECK(world.registry.valid(r_nested->root.entity));
        CHECK_EQ(world.get_component<Parent>(r_nested->root.entity).node.entity, root_kids[0].entity);

        int nested_child_count = 0;
        for (auto e : world.registry.view<NodeName>()) {
            if (world.get_component<NodeName>(e).name == "NestedAdditiveChild") {
                ++nested_child_count;
            }
        }
        CHECK_EQ(nested_child_count, 1);

        // 4. Cross-entity reference remapped to the newly restored SibAfter entity
        REQUIRE(world.registry.any_of<TargetLink>(root_kids[0].entity));
        CHECK_EQ(world.registry.get<TargetLink>(root_kids[0].entity).target, root_kids[2].entity);
    }
}

TEST_CASE("editor::play_session::large_scene_history_and_snapshot_lifetime")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));
    auto& world   = harness.world();
    auto& ctx     = harness.context();
    auto& session = harness.editor().session.play_session;
    auto& truth   = harness.editor().session.truth;
    auto  root    = harness.scene_manager().get_active()->root;
    auto  tree    = ctx.services.get<SceneTree*>();
    tree->begin_batch();
    Entity first = entt::null;
    Entity last  = entt::null;
    for (int i = 0; i < 5000; ++i) {
        last = world.create("Actor");
        world.add_child(root, SceneNode(last));
        world.registry.emplace<PointLight>(last);
        if (i % 100 == 0) world.registry.emplace<SkinnedMesh>(last).bone_matrices.resize(128);
        if (i == 0) first = last;
    }
    tree->end_batch();
    world.registry.emplace<TargetLink>(first, TargetLink{.target = last});
    auto first_id = truth.id_of(first);
    auto last_id  = truth.id_of(last);
    truth.begin_modify_component(world, first, "PointLight", nullptr, "Edit light");
    auto original                                    = world.get_component<PointLight>(first).intensity;
    world.get_component<PointLight>(first).intensity = original + 1;
    truth.end_modify(world, first);
    const auto history = truth.undo_count();
    for (int i = 0; i < 3; ++i) {
        REQUIRE(session.start(ctx));
        auto bytes = session.retained_snapshot_bytes();
        CHECK_GE(bytes, 5000u * sizeof(TransformLocal));
        CHECK_LT(bytes, 64u * 1024 * 1024);
        world.get_component<PointLight>(truth.entity_of(first_id)).intensity = -1;
        REQUIRE(session.stop(ctx));
#if defined(__APPLE__) || defined(__linux__)
        struct rusage usage{};
        REQUIRE_EQ(getrusage(RUSAGE_SELF, &usage), 0);
        auto peak_bytes = static_cast<ulong>(usage.ru_maxrss);
#if defined(__linux__)
        peak_bytes *= 1024;
#endif
        MESSAGE("Process peak RSS after reconstruction (bytes) ", peak_bytes);
        CHECK_GT(peak_bytes, 0u);
#endif
        MESSAGE("5000 actors, start ms ", session.get_last_start_ms(), ", stop ms ", session.get_last_stop_ms(), ", snapshot bytes ", bytes);
        CHECK_LT(session.get_last_start_ms(), 2000.);
        CHECK_LT(session.get_last_stop_ms(), 2000.);
        CHECK_EQ(session.retained_snapshot_bytes(), 0u);
        CHECK_EQ(truth.undo_count(), history);
        first = truth.entity_of(first_id);
        REQUIRE(world.registry.valid(first));
        REQUIRE(world.registry.valid(truth.entity_of(last_id)));
        REQUIRE(world.any_of<TargetLink>(first));
        CHECK_EQ(world.get_component<TargetLink>(first).target, truth.entity_of(last_id));
        CHECK_EQ(world.get_component<PointLight>(first).intensity, original + 1);
        REQUIRE(truth.undo(ctx));
        CHECK_EQ(world.get_component<PointLight>(first).intensity, original);
        REQUIRE(truth.redo(ctx));
    }
}
