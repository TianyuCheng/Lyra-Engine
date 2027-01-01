#include <doctest/doctest.h>

#include <Lyra/Scripting.hpp>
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

TEST_CASE("editor::commands::scene_save_open_and_additive_roundtrip")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    // spawn a uniquely named cube at a known position
    SpawnParams cube_params{};
    cube_params.name     = "SavedCube";
    cube_params.position = Vector3(3.0f, 4.0f, -2.0f);
    auto cube            = harness.scene_manager().spawn_cube(cube_params);
    REQUIRE((cube.entity != entt::null));
    harness.scene_manager().set_dirty(true);
    REQUIRE(harness.step(2));

    // 1. scene.save_as auto-appends .scene extension and clears dirty flag
    Path save_target_no_ext = harness.project().get_assets_root() / "LevelOne";
    Path expected_file      = harness.project().get_assets_root() / "LevelOne.scene";
    harness.dialogs().push_save_file(save_target_no_ext);
    CHECK(ui::command::execute("scene.save_as"));
    REQUIRE(harness.step(2));

    CHECK(fs::exists(expected_file));
    CHECK_FALSE(harness.scene_manager().is_dirty());
    CHECK_FALSE(harness.scene_manager().get_active_path().empty());

    // 2. scene.save on an already-saved scene overwrites directly without opening a file dialog
    harness.dialogs().clear_recorded();
    harness.scene_manager().set_dirty(true);
    CHECK(ui::command::execute("scene.save"));
    CHECK(harness.dialogs().recorded.empty());
    CHECK_FALSE(harness.scene_manager().is_dirty());

    // 3. scene.save_as outside Assets/ triggers an Error alert and does not create a file
    harness.dialogs().clear_recorded();
    Path outside_path = fs::temp_directory_path() / "lyra_outside_save_test.scene";
    harness.dialogs().push_save_file(outside_path);
    CHECK(ui::command::execute("scene.save_as"));
    REQUIRE_EQ(harness.dialogs().recorded.size(), 2);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "save_file");
    CHECK_EQ(harness.dialogs().recorded[1].kind, "alert");
    CHECK_EQ(harness.dialogs().recorded[1].role, ui::StatusRole::Error);
    CHECK_FALSE(fs::exists(outside_path));

    // 4. create a fresh clean scene, then save a second scene for additive loading
    harness.scene_manager().create("SecondScene");
    REQUIRE(harness.step(2));
    CHECK((find_entity_by_name(harness.world(), "SavedCube") == entt::null));

    SpawnParams sphere_params{};
    sphere_params.name     = "AdditiveSphere";
    sphere_params.position = Vector3(-5.0f, 1.0f, 0.0f);
    auto sphere            = harness.scene_manager().spawn_sphere(sphere_params);
    REQUIRE((sphere.entity != entt::null));

    Path second_file = harness.project().get_assets_root() / "LevelTwo.scene";
    harness.dialogs().clear_recorded();
    harness.dialogs().push_save_file(second_file);
    CHECK(ui::command::execute("scene.save_as"));
    CHECK(fs::exists(second_file));

    // 5. scene.open reloads LevelOne.scene and restores SavedCube + transform
    harness.dialogs().clear_recorded();
    harness.dialogs().push_open_file(expected_file);
    CHECK(ui::command::execute("scene.open"));
    REQUIRE(harness.step(2));

    auto loaded_cube = find_entity_by_name(harness.world(), "SavedCube");
    REQUIRE((loaded_cube != entt::null));
    CHECK((find_entity_by_name(harness.world(), "AdditiveSphere") == entt::null));
    auto& loaded_xform = harness.world().get_component<TransformLocal>(loaded_cube);
    CHECK(loaded_xform.position.x == doctest::Approx(3.0f));
    CHECK(loaded_xform.position.y == doctest::Approx(4.0f));
    CHECK(loaded_xform.position.z == doctest::Approx(-2.0f));

    // 6. scene.load_additive merges LevelTwo.scene alongside LevelOne.scene
    harness.dialogs().clear_recorded();
    harness.dialogs().push_open_file(second_file);
    CHECK(ui::command::execute("scene.load_additive"));
    REQUIRE(harness.step(2));

    CHECK((find_entity_by_name(harness.world(), "SavedCube") != entt::null));
    CHECK((find_entity_by_name(harness.world(), "AdditiveSphere") != entt::null));
}

TEST_CASE("editor::commands::scene_save_unsaved_delegates_to_save_as")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    CHECK(harness.scene_manager().get_active_path().empty());

    Path target = harness.project().get_assets_root() / "DelegatedSave.scene";
    harness.dialogs().push_save_file(target);
    CHECK(ui::command::execute("scene.save"));

    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "save_file");
    CHECK(fs::exists(target));
}

TEST_CASE("editor::commands::entity_creation_and_parenting")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();

    // root-level entity creation commands attach to active->root and auto-select the created entity
    harness.selection().node = SceneNode{};
    harness.scene_manager().set_dirty(false);

    const auto active_root = harness.scene_manager().get_active()->root;
    REQUIRE((active_root.entity != entt::null));

    usize cams_before         = world.registry.view<Camera>().size();
    usize dir_lights_before   = world.registry.view<DirectionalLight>().size();
    usize suns_before         = world.registry.view<Sun>().size();
    usize point_lights_before = world.registry.view<PointLight>().size();
    usize spot_lights_before  = world.registry.view<SpotLight>().size();
    usize meshes_before       = world.registry.view<Mesh>().size();

    CHECK(ui::command::execute("entity.create_empty"));
    CHECK(harness.scene_manager().is_dirty());

    auto empty_node = find_entity_by_name(world, "ChildNode");
    REQUIRE((empty_node != entt::null));
    CHECK_EQ(harness.selection().node.entity, empty_node);
    REQUIRE(world.any_of<Parent>(empty_node));
    CHECK_EQ(world.get_component<Parent>(empty_node).node.entity, active_root.entity);

    // creating under an active selection parents new entities beneath it and auto-selects each new child
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_camera"));
    CHECK_NE(harness.selection().node.entity, empty_node);

    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_dir_light"));

    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_sun"));

    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_point_light"));

    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_spot_light"));

    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_cube"));
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_sphere"));
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_plane"));
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_cylinder"));
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_icosphere"));
    REQUIRE(harness.step(2));

    CHECK_EQ(world.registry.view<Camera>().size(), cams_before + 1);
    CHECK_EQ(world.registry.view<DirectionalLight>().size(), dir_lights_before + 2); // dir_light + sun
    CHECK_EQ(world.registry.view<Sun>().size(), suns_before + 1);
    CHECK_EQ(world.registry.view<PointLight>().size(), point_lights_before + 1);
    CHECK_EQ(world.registry.view<SpotLight>().size(), spot_lights_before + 1);
    CHECK_EQ(world.registry.view<Mesh>().size(), meshes_before + 5);

    REQUIRE(world.any_of<Children>(empty_node));
    CHECK_EQ(world.get_component<Children>(empty_node).nodes.size(), 10);

    // unique name resolution when creating two empty children under the same parent
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_empty"));
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_empty"));
    CHECK_EQ(world.get_component<Children>(empty_node).nodes.size(), 12);
}

TEST_CASE("editor::commands::global_edit_actions_and_clipboard")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();
    auto& truth = harness.editor().session.truth;

    // create an entity with a child and custom component value
    harness.selection().node = SceneNode{};
    CHECK(ui::command::execute("entity.create_point_light"));
    Entity light = harness.selection().node.entity;
    REQUIRE((light != entt::null));
    world.get_component<PointLight>(light).intensity = 420.0f;

    CHECK(ui::command::execute("entity.create_cube"));
    Entity child_cube = harness.selection().node.entity;
    REQUIRE((child_cube != entt::null));
    REQUIRE(world.any_of<Parent>(child_cube));
    CHECK_EQ(world.get_component<Parent>(child_cube).node.entity, light);

    // duplicate parent entity via global command (clones subtree and auto-selects duplicate)
    harness.selection().node = SceneNode(light);
    CHECK(ui::command::execute("edit.duplicate"));
    Entity dup = harness.selection().node.entity;
    REQUIRE((dup != entt::null));
    CHECK_NE(dup, light);
    REQUIRE(world.any_of<PointLight>(dup));
    CHECK_EQ(world.get_component<PointLight>(dup).intensity, doctest::Approx(420.0f));
    REQUIRE(world.any_of<Children>(dup));
    CHECK_EQ(world.get_component<Children>(dup).nodes.size(), 1);

    // copy + paste while source is still selected pastes as sibling under active->root
    harness.selection().node = SceneNode(light);
    CHECK(ui::command::execute("edit.copy"));
    CHECK(harness.editor().session.clipboard.has_data());
    CHECK(ui::command::execute("edit.paste"));
    Entity pasted_sibling = harness.selection().node.entity;
    REQUIRE((pasted_sibling != entt::null));
    CHECK_NE(pasted_sibling, light);
    REQUIRE(world.any_of<Parent>(pasted_sibling));
    CHECK_EQ(world.get_component<Parent>(pasted_sibling).node.entity, harness.scene_manager().get_active()->root.entity);

    // paste into a different selected parent attaches beneath that parent
    harness.selection().node = SceneNode{};
    CHECK(ui::command::execute("entity.create_empty"));
    Entity folder = harness.selection().node.entity;
    REQUIRE((folder != entt::null));

    harness.selection().node = SceneNode(folder);
    CHECK(ui::command::execute("edit.paste"));
    Entity pasted_child = harness.selection().node.entity;
    REQUIRE((pasted_child != entt::null));
    REQUIRE(world.any_of<Parent>(pasted_child));
    CHECK_EQ(world.get_component<Parent>(pasted_child).node.entity, folder);

    // cut removes entity (undoable) and paste re-instantiates it
    harness.selection().node = SceneNode(dup);
    CHECK(ui::command::execute("edit.cut"));
    CHECK_FALSE(world.registry.valid(dup));
    CHECK((harness.selection().node.entity == entt::null));
    CHECK(truth.can_undo());

    CHECK(ui::command::execute("edit.paste"));
    Entity repasted = harness.selection().node.entity;
    REQUIRE((repasted != entt::null));
    CHECK(world.any_of<PointLight>(repasted));

    // deselect via global command (Esc)
    CHECK(ui::command::execute("edit.deselect"));
    CHECK((harness.selection().node.entity == entt::null));

    // delete via global command (Del)
    harness.selection().node = SceneNode(repasted);
    CHECK(ui::command::execute("edit.delete"));
    CHECK_FALSE(world.registry.valid(repasted));
    CHECK((harness.selection().node.entity == entt::null));

    // rename command opens shared rename modal without crashing
    harness.selection().node = SceneNode(light);
    CHECK(ui::command::execute("edit.rename"));
    REQUIRE(harness.step(2));
    reset_editor_modals();
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::commands::scene_reload_recent_and_close_requested")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    // scene.reload is disabled before the scene has a path
    auto reload_cmd = ui::command::get_command("scene.reload");
    REQUIRE(reload_cmd != nullptr);
    CHECK_FALSE(reload_cmd->is_enabled());

    // save a scene and verify it is recorded in recent scenes
    CHECK(ui::command::execute("entity.create_cube"));
    Path save_path = harness.project().get_assets_root() / "ReloadTest.scene";
    harness.dialogs().push_save_file(save_path);
    CHECK(ui::command::execute("scene.save_as"));
    REQUIRE(harness.step(2));

    CHECK(reload_cmd->is_enabled());
    REQUIRE_FALSE(harness.editor().session.recent_scenes.empty());
    CHECK_EQ(harness.editor().session.recent_scenes.entries().front(), "app://ReloadTest.scene");

    // mutate scene (create PointLight) -> declining reload keeps the mutation
    CHECK(ui::command::execute("entity.create_point_light"));
    CHECK(harness.scene_manager().is_dirty());
    CHECK((find_entity_by_name(harness.world(), "PointLight") != entt::null));

    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(false);
    CHECK(ui::command::execute("scene.reload"));
    CHECK((find_entity_by_name(harness.world(), "PointLight") != entt::null));

    // confirming reload discards unsaved changes and restores saved state
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(true);
    CHECK(ui::command::execute("scene.reload"));
    REQUIRE(harness.step(2));
    CHECK_FALSE(harness.scene_manager().is_dirty());
    CHECK((find_entity_by_name(harness.world(), "PointLight") == entt::null));
    CHECK((find_entity_by_name(harness.world(), "Cube") != entt::null));

    // clear recent scenes
    CHECK(ui::command::execute("scene.clear_recent"));
    CHECK(harness.editor().session.recent_scenes.empty());

    // unsaved-changes confirmation guard on window close
    CHECK(ui::command::execute("entity.create_spot_light"));
    CHECK(harness.scene_manager().is_dirty());

    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(false);
    harness.dialogs().push_confirm(false);
    mockwindow::request_close(harness.window_handle());
    REQUIRE_EQ(harness.dialogs().recorded.size(), 2);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
    CHECK(harness.step(1)); // window stayed open because close was cancelled

    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(false);
    harness.dialogs().push_confirm(true);
    mockwindow::request_close(harness.window_handle());
    mockwindow::request_close(harness.window_handle());
    REQUIRE_EQ(harness.dialogs().recorded.size(), 2);
    CHECK_FALSE(harness.step(1)); // window closed after confirmation
}

TEST_CASE("editor::commands::panel_visibility_hierarchy_filter_and_sim_state")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    // panel visibility flags & reset_layout restore
    auto& vis          = harness.editor().panel_visibility;
    vis.show_console   = false;
    vis.show_inspector = false;
    REQUIRE(harness.step(2));
    CHECK_FALSE(vis.show_console);
    CHECK_FALSE(vis.show_inspector);

    CHECK(ui::command::execute("window.reset_layout"));
    CHECK(vis.show_scene);
    CHECK(vis.show_hierarchy);
    CHECK(vis.show_inspector);
    CHECK(vis.show_assets);
    CHECK(vis.show_console);

    // HierarchyView::subtree_matches_filter prunes non-matching parent branches
    auto& world = harness.world();
    auto& tree  = harness.scene_tree();

    Entity branch_a = world.create("BranchAlpha");
    Entity leaf_a   = world.create("LeafApple");
    world.add_child(SceneNode(branch_a), SceneNode(leaf_a));

    Entity branch_b = world.create("BranchBeta");
    Entity leaf_b   = world.create("LeafBanana");
    world.add_child(SceneNode(branch_b), SceneNode(leaf_b));

    REQUIRE(harness.step(2));

    auto idx_a = tree.find_node(branch_a);
    auto idx_b = tree.find_node(branch_b);
    REQUIRE_NE(idx_a, SceneTree::INVALID_NODE);
    REQUIRE_NE(idx_b, SceneTree::INVALID_NODE);

    CHECK(HierarchyView::subtree_matches_filter(world, tree, idx_a, "apple"));
    CHECK_FALSE(HierarchyView::subtree_matches_filter(world, tree, idx_b, "apple"));
    CHECK(HierarchyView::subtree_matches_filter(world, tree, idx_b, "BETA"));

    // SceneView keyboard_nav_active tracks ScriptLayer::get_simulation_state() (false in EDIT even if clock->paused == false)
    harness.frame_time().paused = false;
    auto scripting              = harness.context().services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);
    scripting->set_simulation_state(SimulationState::EDIT);
    REQUIRE(harness.step(2));
    CHECK_FALSE(harness.editor().scene.is_keyboard_nav_active());

    scripting->set_simulation_state(SimulationState::PLAY);
    REQUIRE(harness.step(2));
    CHECK(harness.editor().scene.is_keyboard_nav_active());

    scripting->set_simulation_state(SimulationState::PAUSED);
    REQUIRE(harness.step(2));
    CHECK_FALSE(harness.editor().scene.is_keyboard_nav_active());

    scripting->set_simulation_state(SimulationState::EDIT);
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::commands::asset_server_commands")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ams          = harness.asset_server();
    bool  was_watching = ams.is_watching();

    CHECK(ui::command::execute("assets.toggle_watching"));
    CHECK_EQ(ams.is_watching(), !was_watching);

    CHECK(ui::command::execute("assets.toggle_watching"));
    CHECK_EQ(ams.is_watching(), was_watching);

    CHECK(ui::command::execute("assets.flush"));
    CHECK(fs::exists(harness.project().get_registry_path()));

    CHECK(ui::command::execute("assets.purge"));
    CHECK(ui::command::execute("assets.reimport_all"));
    REQUIRE(harness.step(2));
}

TEST_CASE("editor::persistence::authorable_components_roundtrip_and_unpersisted_guard")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& sm    = harness.scene_manager();
    auto& truth = harness.editor().session.truth;
    auto  root  = sm.get_active()->root;
    REQUIRE((root.entity != entt::null));

    // 1. Author every SceneAsset v3 component (PointLight, SpotLight, SkyLight, VolumeMedium, Cloudscape, full Camera, Disabled<T>)
    Entity pl = create_point_light_entity(ctx, root);
    world.set_name(SceneNode(pl), "RoundtripPoint");
    world.get_component<PointLight>(pl).color     = Vector3(0.2f, 0.6f, 0.9f);
    world.get_component<PointLight>(pl).intensity = 420.0f;
    world.get_component<PointLight>(pl).falloff   = 25.0f;
    world.registry.emplace_or_replace<Disabled<PointLight>>(pl);

    Entity sl = create_spot_light_entity(ctx, root);
    world.set_name(SceneNode(sl), "RoundtripSpot");
    world.get_component<SpotLight>(sl).intensity = 777.0f;
    world.get_component<SpotLight>(sl).angle     = Vector2(0.3f, 0.7f);

    Entity sky = create_empty_entity(ctx, root);
    world.set_name(SceneNode(sky), "RoundtripSky");
    world.add_component<SkyLight>(SceneNode(sky), SkyLight{.intensity = 2.5f, .color = Vector3(0.4f, 0.5f, 0.8f)});

    Entity fog = create_empty_entity(ctx, root);
    world.set_name(SceneNode(fog), "RoundtripFog");
    world.add_component<VolumeMedium>(SceneNode(fog), VolumeMedium{.shape = VolumeShape::BOX, .extents = Vector3(8.0f, 3.0f, 6.0f), .density = 0.15f});

    Entity clouds = create_empty_entity(ctx, root);
    world.set_name(SceneNode(clouds), "RoundtripClouds");
    world.add_component<Cloudscape>(SceneNode(clouds), Cloudscape{.coverage = 0.65f, .density_scale = 0.9f, .max_steps = 48u});

    Entity cam = create_camera_entity(ctx, root);
    world.set_name(SceneNode(cam), "RoundtripCam");
    auto& cam_c      = world.get_component<Camera>(cam);
    cam_c.type       = ProjectionType::ORTHOGRAPHIC;
    cam_c.fov        = 45.0f;
    cam_c.size       = 18.0f;
    cam_c.near_plane = 0.25f;
    cam_c.far_plane  = 2500.0f;
    cam_c.priority   = 7;
    cam_c.active     = false;

    CHECK(sm.find_unpersisted_components().empty());

    Path save_path = harness.project().get_assets_root() / "AuthorableRoundtrip.scene";
    harness.dialogs().push_save_file(save_path);
    CHECK(ui::command::execute("scene.save_as"));
    REQUIRE(harness.step(2));
    CHECK_FALSE(sm.is_dirty());
    CHECK(truth.is_at_saved_state());

    // Reload from disk and verify every single authored component survived
    REQUIRE(sm.load(Path("app://AuthorableRoundtrip.scene"), LoadMode::SINGLE).has_value());
    REQUIRE(harness.step(2));

    Entity r_pl = find_entity_by_name(world, "RoundtripPoint");
    REQUIRE((r_pl != entt::null));
    REQUIRE(world.any_of<PointLight>(r_pl));
    CHECK_EQ(world.get_component<PointLight>(r_pl).intensity, doctest::Approx(420.0f));
    CHECK_EQ(world.get_component<PointLight>(r_pl).falloff, doctest::Approx(25.0f));
    CHECK_EQ(world.get_component<PointLight>(r_pl).color.b, doctest::Approx(0.9f));
    CHECK(world.any_of<Disabled<PointLight>>(r_pl));

    Entity r_sl = find_entity_by_name(world, "RoundtripSpot");
    REQUIRE((r_sl != entt::null));
    REQUIRE(world.any_of<SpotLight>(r_sl));
    CHECK_EQ(world.get_component<SpotLight>(r_sl).intensity, doctest::Approx(777.0f));
    CHECK_EQ(world.get_component<SpotLight>(r_sl).angle.y, doctest::Approx(0.7f));

    Entity r_sky = find_entity_by_name(world, "RoundtripSky");
    REQUIRE((r_sky != entt::null));
    REQUIRE(world.any_of<SkyLight>(r_sky));
    CHECK_EQ(world.get_component<SkyLight>(r_sky).intensity, doctest::Approx(2.5f));

    Entity r_fog = find_entity_by_name(world, "RoundtripFog");
    REQUIRE((r_fog != entt::null));
    REQUIRE(world.any_of<VolumeMedium>(r_fog));
    CHECK_EQ(world.get_component<VolumeMedium>(r_fog).shape, VolumeShape::BOX);
    CHECK_EQ(world.get_component<VolumeMedium>(r_fog).density, doctest::Approx(0.15f));

    Entity r_clouds = find_entity_by_name(world, "RoundtripClouds");
    REQUIRE((r_clouds != entt::null));
    REQUIRE(world.any_of<Cloudscape>(r_clouds));
    CHECK_EQ(world.get_component<Cloudscape>(r_clouds).coverage, doctest::Approx(0.65f));
    CHECK_EQ(world.get_component<Cloudscape>(r_clouds).max_steps, 48u);

    Entity r_cam = find_entity_by_name(world, "RoundtripCam");
    REQUIRE((r_cam != entt::null));
    REQUIRE(world.any_of<Camera>(r_cam));
    CHECK_EQ(world.get_component<Camera>(r_cam).type, ProjectionType::ORTHOGRAPHIC);
    CHECK_EQ(world.get_component<Camera>(r_cam).size, doctest::Approx(18.0f));
    CHECK_EQ(world.get_component<Camera>(r_cam).far_plane, doctest::Approx(2500.0f));
    CHECK_EQ(world.get_component<Camera>(r_cam).priority, 7);
    CHECK_FALSE(world.get_component<Camera>(r_cam).active);

    // 2. C2 guard: attaching an unpersisted reflected component must prompt on Save and never silently mark saved
    CHECK(harness.editor().inspector.add_component(ctx, SceneNode(r_pl), "TargetLink"));
    CHECK_FALSE(sm.find_unpersisted_components().empty());

    REQUIRE(sm.save_active().has_value());
    CHECK(sm.is_dirty());

    // Cancelling confirm aborts save and leaves scene dirty
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(false);
    CHECK(ui::command::execute("scene.save"));
    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
    CHECK(sm.is_dirty());

    // Confirming save writes supported data but STILL keeps scene dirty (no silent mark_saved)
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(true);
    CHECK(ui::command::execute("scene.save"));
    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK(sm.is_dirty());
}

TEST_CASE("editor::persistence::partial_save_invalidates_checkpoint_and_empty_mesh_roundtrip")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& sm    = harness.scene_manager();
    auto& truth = harness.editor().session.truth;
    auto  root  = sm.get_active()->root;
    REQUIRE((root.entity != entt::null));

    // 1. R6 regression: empty Mesh component (no geometry GUID, only material GUID) survives Save/Load
    constexpr AssetID mat_guid   = 0x1122334455667788ULL;
    Entity            empty_mesh = create_empty_entity(ctx, root);
    world.set_name(SceneNode(empty_mesh), "EmptyMeshWithMat");
    world.add_component<Mesh>(SceneNode(empty_mesh), Mesh{
                                                         .mesh     = MeshAssetHandle{},
                                                         .material = MaterialAssetHandle(mat_guid),
                                                     });
    CHECK(sm.find_unpersisted_components().empty());

    Path save_path = harness.project().get_assets_root() / "PartialSaveCheckpoint.scene";
    harness.dialogs().push_save_file(save_path);
    REQUIRE(ui::command::execute("scene.save_as"));
    REQUIRE(harness.step(2));
    CHECK_FALSE(sm.is_dirty());
    CHECK(truth.is_at_saved_state());

    REQUIRE(sm.load(Path("app://PartialSaveCheckpoint.scene"), LoadMode::SINGLE).has_value());
    REQUIRE(harness.step(2));

    Entity reloaded_mesh = find_entity_by_name(world, "EmptyMeshWithMat");
    REQUIRE((reloaded_mesh != entt::null));
    REQUIRE(world.any_of<Mesh>(reloaded_mesh));
    CHECK_FALSE(world.get_component<Mesh>(reloaded_mesh).mesh.valid());
    CHECK_EQ(world.get_component<Mesh>(reloaded_mesh).material.guid, mat_guid);

    // 2. R6 regression: partial save followed by Undo back to the previous saved cursor MUST remain dirty
    CHECK_FALSE(sm.is_dirty());
    CHECK(truth.is_at_saved_state());

    // Edit 1: attach unsupported component (TargetLink)
    REQUIRE(harness.editor().inspector.add_component(ctx, SceneNode(reloaded_mesh), "TargetLink"));
    // Edit 2: modify supported TransformLocal position
    truth.begin_modify(world, reloaded_mesh, "Move Mesh");
    world.get_component<TransformLocal>(reloaded_mesh).position = Vector3(11.0f, 22.0f, 33.0f);
    truth.end_modify(world, reloaded_mesh);
    CHECK(sm.is_dirty());

    // Accept partial save (writes the modified transform to disk, omits TargetLink)
    harness.dialogs().clear_recorded();
    harness.dialogs().push_confirm(true);
    REQUIRE(ui::command::execute("scene.save"));
    CHECK(sm.is_dirty());
    CHECK_FALSE(truth.is_at_saved_state());

    // Undo BOTH edits back to original pre-edit cursor: disk has moved transform while memory reverted -> MUST stay dirty!
    REQUIRE(ui::command::execute("edit.undo"));
    REQUIRE(ui::command::execute("edit.undo"));
    CHECK(sm.is_dirty());
    CHECK_FALSE(truth.is_at_saved_state());
}

TEST_CASE("editor::persistence::central_registry_all_supported_components_and_disabled_roundtrip")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& sm    = harness.scene_manager();
    auto  root  = sm.get_active()->root;
    REQUIRE((root.entity != entt::null));

    const auto& reg       = ComponentPersistenceRegistry::instance();
    auto        scripting = ctx.services.get<ScriptLayer*>();
    usize       supported = 0;
    for (const auto& descriptor : scripting->get_components()) {
        if (!descriptor.persistence) continue;
        auto policy = descriptor.persistence();
        if (!policy || policy->policy != PersistencePolicy::PERSISTED) continue;
        CHECK_EQ(StringView(policy->name), StringView(descriptor.name));
        ++supported;
    }
    CHECK_GE(supported, 22u);
    CHECK(reg.is_name_persisted("Mesh"));
    CHECK(reg.is_name_persisted("Camera"));
    CHECK(reg.is_name_persisted("FlyCamera"));
    CHECK(reg.is_name_persisted("CameraExposure"));
    CHECK(reg.is_name_persisted("DirectionalLight"));
    CHECK(reg.is_name_persisted("PointLight"));
    CHECK(reg.is_name_persisted("SpotLight"));
    CHECK(reg.is_name_persisted("SkyLight"));
    CHECK(reg.is_name_persisted("Sun"));
    CHECK(reg.is_name_persisted("VolumeMedium"));
    CHECK(reg.is_name_persisted("Cloudscape"));

    // Author EVERY persisted component WITH its Disabled<T> tag on one entity
    Entity all_e = create_empty_entity(ctx, root);
    world.set_name(SceneNode(all_e), "AllPersistedDisabled");

    world.add_component<Mesh>(SceneNode(all_e), Mesh{.material = MaterialAssetHandle(0x123456ULL)});
    world.registry.emplace<Disabled<Mesh>>(all_e);
    world.registry.emplace<Disabled<TransformLocal>>(all_e);

    world.add_component<Camera>(SceneNode(all_e), Camera{.fov = 52.0f});
    world.registry.emplace<Disabled<Camera>>(all_e);

    world.add_component<FlyCamera>(SceneNode(all_e), FlyCamera{.move_speed = 22.0f});
    world.registry.emplace<Disabled<FlyCamera>>(all_e);

    world.add_component<CameraExposure>(SceneNode(all_e), CameraExposure{.iso = 400.0f});
    world.registry.emplace<Disabled<CameraExposure>>(all_e);

    world.add_component<DirectionalLight>(SceneNode(all_e), DirectionalLight{.intensity = 50000.0f});
    world.registry.emplace<Disabled<DirectionalLight>>(all_e);

    world.add_component<PointLight>(SceneNode(all_e), PointLight{.intensity = 333.0f});
    world.registry.emplace<Disabled<PointLight>>(all_e);

    world.add_component<SpotLight>(SceneNode(all_e), SpotLight{.intensity = 444.0f});
    world.registry.emplace<Disabled<SpotLight>>(all_e);

    world.add_component<SkyLight>(SceneNode(all_e), SkyLight{.intensity = 1.75f});
    world.registry.emplace<Disabled<SkyLight>>(all_e);

    world.add_component<Sun>(SceneNode(all_e), Sun{.halo_size = 15.0f});
    world.registry.emplace<Disabled<Sun>>(all_e);

    world.add_component<VolumeMedium>(SceneNode(all_e), VolumeMedium{.density = 0.25f});
    world.registry.emplace<Disabled<VolumeMedium>>(all_e);

    world.add_component<Cloudscape>(SceneNode(all_e), Cloudscape{.coverage = 0.42f});
    world.registry.emplace<Disabled<Cloudscape>>(all_e);

    auto& rb           = world.registry.emplace<RigidBodyComponent>(all_e);
    rb.motion_type     = MotionType::Kinematic;
    rb.mass            = 4.25f;
    rb.collision_layer = static_cast<ushort>(7u);
    world.registry.emplace<Disabled<RigidBodyComponent>>(all_e);
    auto& col        = world.registry.emplace<ColliderComponent>(all_e);
    col.shape_type   = ShapeType::Capsule;
    col.half_extents = Vector3(1.25f, 2.5f, 3.75f);
    col.radius       = 1.5f;
    col.custom_mesh  = MeshAssetHandle(0xABCDEF123456ULL);
    world.registry.emplace<Disabled<ColliderComponent>>(all_e);
    world.registry.emplace<CharacterControllerComponent>(all_e).step_height = 0.75f;
    world.registry.emplace<Disabled<CharacterControllerComponent>>(all_e);
    world.registry.emplace<OrbitCamera>(all_e).distance = 41.0f;
    world.registry.emplace<Disabled<OrbitCamera>>(all_e);
    world.registry.emplace<AudioListenerComponent>(all_e).gain = 0.25f;
    world.registry.emplace<Disabled<AudioListenerComponent>>(all_e);
    world.registry.emplace<AudioSourceComponent>(all_e).volume = 0.75f;
    world.registry.emplace<Disabled<AudioSourceComponent>>(all_e);
    world.registry.emplace<Animator>(all_e).speed = 3.0f;
    world.registry.emplace<Disabled<Animator>>(all_e);
    world.registry.emplace<SkinnedMesh>(all_e).cast_shadows = false;
    world.registry.emplace<Disabled<SkinnedMesh>>(all_e);
    world.registry.emplace<SDFVolume>(all_e).parameters = Vector4(2.5f);
    world.registry.emplace<Disabled<SDFVolume>>(all_e);
    world.registry.emplace<GaussianSplatComponent>(all_e).opacity_scale = 0.25f;
    world.registry.emplace<Disabled<GaussianSplatComponent>>(all_e);
    CHECK(sm.find_unpersisted_components().empty());

    REQUIRE(sm.save(Path("app://AllComponentsDisabled.scene")).has_value());
    REQUIRE(sm.load(Path("app://AllComponentsDisabled.scene"), LoadMode::SINGLE).has_value());
    REQUIRE(harness.step(2));

    Entity r = find_entity_by_name(world, "AllPersistedDisabled");
    REQUIRE((r != entt::null));
    CHECK(world.any_of<Disabled<TransformLocal>>(r));
    CHECK(world.any_of<Mesh>(r));
    CHECK(world.any_of<Disabled<Mesh>>(r));
    CHECK(world.any_of<Camera>(r));
    CHECK(world.any_of<Disabled<Camera>>(r));
    CHECK(world.any_of<FlyCamera>(r));
    CHECK(world.any_of<Disabled<FlyCamera>>(r));
    CHECK(world.any_of<CameraExposure>(r));
    CHECK(world.any_of<Disabled<CameraExposure>>(r));
    CHECK(world.any_of<DirectionalLight>(r));
    CHECK(world.any_of<Disabled<DirectionalLight>>(r));
    CHECK(world.any_of<PointLight>(r));
    CHECK(world.any_of<Disabled<PointLight>>(r));
    CHECK(world.any_of<SpotLight>(r));
    CHECK(world.any_of<Disabled<SpotLight>>(r));
    CHECK(world.any_of<SkyLight>(r));
    CHECK(world.any_of<Disabled<SkyLight>>(r));
    CHECK(world.any_of<Sun>(r));
    CHECK(world.any_of<Disabled<Sun>>(r));
    CHECK(world.any_of<VolumeMedium>(r));
    CHECK(world.any_of<Disabled<VolumeMedium>>(r));
    CHECK(world.any_of<Cloudscape>(r));
    CHECK(world.any_of<Disabled<Cloudscape>>(r));
    REQUIRE(world.any_of<RigidBodyComponent>(r));
    CHECK(world.any_of<Disabled<RigidBodyComponent>>(r));
    CHECK_EQ(world.get_component<RigidBodyComponent>(r).motion_type, MotionType::Kinematic);
    CHECK(world.get_component<RigidBodyComponent>(r).mass == 4.25f);
    CHECK_EQ(world.get_component<RigidBodyComponent>(r).collision_layer, static_cast<ushort>(7u));
    REQUIRE(world.any_of<ColliderComponent>(r));
    CHECK(world.any_of<Disabled<ColliderComponent>>(r));
    CHECK_EQ(world.get_component<ColliderComponent>(r).shape_type, ShapeType::Capsule);
    CHECK_EQ(world.get_component<ColliderComponent>(r).half_extents, Vector3(1.25f, 2.5f, 3.75f));
    CHECK(world.get_component<ColliderComponent>(r).radius == 1.5f);
    CHECK_EQ(world.get_component<ColliderComponent>(r).custom_mesh.guid, 0xABCDEF123456ULL);
    REQUIRE(world.any_of<CharacterControllerComponent>(r));
    CHECK(world.any_of<Disabled<CharacterControllerComponent>>(r));
    CHECK(world.get_component<CharacterControllerComponent>(r).step_height == 0.75f);
    REQUIRE(world.any_of<OrbitCamera>(r));
    CHECK(world.any_of<Disabled<OrbitCamera>>(r));
    CHECK(world.get_component<OrbitCamera>(r).distance == 41.0f);
    REQUIRE(world.any_of<AudioListenerComponent>(r));
    CHECK(world.any_of<Disabled<AudioListenerComponent>>(r));
    CHECK(world.get_component<AudioListenerComponent>(r).gain == 0.25f);
    REQUIRE(world.any_of<AudioSourceComponent>(r));
    CHECK(world.any_of<Disabled<AudioSourceComponent>>(r));
    CHECK(world.get_component<AudioSourceComponent>(r).volume == 0.75f);
    REQUIRE(world.any_of<Animator>(r));
    CHECK(world.any_of<Disabled<Animator>>(r));
    CHECK(world.get_component<Animator>(r).speed == 3.0f);
    REQUIRE(world.any_of<SkinnedMesh>(r));
    CHECK(world.any_of<Disabled<SkinnedMesh>>(r));
    CHECK(world.get_component<SkinnedMesh>(r).cast_shadows == false);
    REQUIRE(world.any_of<SDFVolume>(r));
    CHECK(world.any_of<Disabled<SDFVolume>>(r));
    CHECK(world.get_component<SDFVolume>(r).parameters == Vector4(2.5f));
    REQUIRE(world.any_of<GaussianSplatComponent>(r));
    CHECK(world.any_of<Disabled<GaussianSplatComponent>>(r));
    CHECK(world.get_component<GaussianSplatComponent>(r).opacity_scale == 0.25f);
}

TEST_CASE("editor::close::play_cancel_and_save_authored_scene")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));
    auto& scene = harness.scene_manager();
    REQUIRE(scene.save(Path("app://Close.scene")).has_value());
    REQUIRE(ui::command::execute("entity.create_point_light"));
    REQUIRE(scene.is_dirty());
    auto& session = harness.editor().session.play_session;
    REQUIRE(session.start(harness.context()));
    scene.set_dirty(false);
    {
        int  confirmations = 0;
        auto handler       = harness.dialogs().make_handler();
        handler.confirm    = [&](const String&, const String&) {
            if (++confirmations == 1) mockwindow::request_close(harness.window_handle());
            return false;
        };
        ui::dialog::ScopedDialogHandler guard(std::move(handler));
        mockwindow::request_close(harness.window_handle());
        CHECK_EQ(confirmations, 2);
    }
    REQUIRE(harness.step(1));
    CHECK(session.has_snapshot());
    harness.dialogs().push_confirm(true);
    mockwindow::request_close(harness.window_handle());
    CHECK_FALSE(session.has_snapshot());
    CHECK_FALSE(scene.is_dirty());
    CHECK_FALSE(harness.step(1));
}
