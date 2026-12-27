#include <doctest/doctest.h>

#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"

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

    // root-level entity creation commands
    harness.selection().node = SceneNode{};
    harness.scene_manager().set_dirty(false);

    usize cams_before         = world.registry.view<Camera>().size();
    usize dir_lights_before   = world.registry.view<DirectionalLight>().size();
    usize suns_before         = world.registry.view<Sun>().size();
    usize point_lights_before = world.registry.view<PointLight>().size();

    CHECK(ui::command::execute("entity.create_empty"));
    CHECK(harness.scene_manager().is_dirty());

    auto empty_node = find_entity_by_name(world, "ChildNode");
    REQUIRE((empty_node != entt::null));

    // creating under an active selection parents new entities beneath it
    harness.selection().node = SceneNode(empty_node);
    CHECK(ui::command::execute("entity.create_camera"));
    CHECK(ui::command::execute("entity.create_dir_light"));
    CHECK(ui::command::execute("entity.create_sun"));
    CHECK(ui::command::execute("entity.create_point_light"));
    REQUIRE(harness.step(2));

    CHECK_EQ(world.registry.view<Camera>().size(), cams_before + 1);
    CHECK_EQ(world.registry.view<DirectionalLight>().size(), dir_lights_before + 2); // dir_light + sun
    CHECK_EQ(world.registry.view<Sun>().size(), suns_before + 1);
    CHECK_EQ(world.registry.view<PointLight>().size(), point_lights_before + 1);

    REQUIRE(world.any_of<Children>(empty_node));
    CHECK_EQ(world.get_component<Children>(empty_node).nodes.size(), 4);

    // unique name resolution when creating a second empty child under the same parent
    CHECK(ui::command::execute("entity.create_empty"));
    CHECK(ui::command::execute("entity.create_empty"));
    CHECK_EQ(world.get_component<Children>(empty_node).nodes.size(), 6);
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
