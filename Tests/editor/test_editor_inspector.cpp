#include <doctest/doctest.h>

#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"

using namespace lyra;
using namespace lyra::testing;

static const ComponentDescriptor* find_descriptor(const ScriptLayer& scripting, StringView name)
{
    for (const auto& desc : scripting.get_components()) {
        if (desc.name && StringView(desc.name) == name) {
            return &desc;
        }
    }
    return nullptr;
}

TEST_CASE("editor::inspector::component_descriptor_authoring_hooks")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto scripting = harness.context().services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    auto point_light = find_descriptor(*scripting, "PointLight");
    REQUIRE(point_light != nullptr);
    CHECK(point_light->display_name != nullptr);
    CHECK(point_light->has_component != nullptr);
    CHECK(point_light->add_component != nullptr);
    CHECK(point_light->remove_component != nullptr);
    CHECK(point_light->reset_component != nullptr);
    CHECK(point_light->clone_component != nullptr);
    CHECK(point_light->is_disabled != nullptr);
    CHECK(point_light->set_disabled != nullptr);
    CHECK(point_light->snapshot != nullptr);
    CHECK(point_light->restore != nullptr);
    CHECK(point_light->inspect != nullptr);
    CHECK(point_light->inspect_fields != nullptr);

    auto& world = harness.world();
    auto  src   = SceneNode(world.create("CloneSrc"));
    auto  dst   = SceneNode(world.create("CloneDst"));

    CHECK(point_light->add_component(world, src));
    CHECK_FALSE(point_light->add_component(world, src)); // already present
    world.get_component<PointLight>(src).intensity = 777.0f;
    point_light->set_disabled(world, src, true);
    CHECK(point_light->is_disabled(world, src));
    CHECK(world.any_of<Disabled<PointLight>>(src));

    // clone_component copies values AND Disabled<T> state
    CHECK(point_light->clone_component(world, src, dst));
    REQUIRE(world.any_of<PointLight>(dst));
    CHECK_EQ(world.get_component<PointLight>(dst).intensity, doctest::Approx(777.0f));
    CHECK(point_light->is_disabled(world, dst));
    CHECK(world.any_of<Disabled<PointLight>>(dst));

    // remove_component cleans up both T and Disabled<T>
    point_light->remove_component(world, dst);
    CHECK_FALSE(world.any_of<PointLight>(dst));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(dst));
}

TEST_CASE("editor::inspector::add_remove_reset_disable_and_undo")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world     = harness.world();
    auto& inspector = harness.editor().inspector;
    auto& truth     = harness.editor().truth;

    // create an empty entity and select it
    harness.selection().node = SceneNode{};
    CHECK(ui::command::execute("entity.create_empty"));
    Entity entity = harness.selection().node.entity;
    REQUIRE((entity != entt::null));
    REQUIRE(harness.step(2));

    // TransformLocal cannot be removed or disabled
    CHECK_FALSE(inspector.remove_component(harness.context(), SceneNode(entity), "TransformLocal"));
    CHECK_FALSE(inspector.set_component_disabled(harness.context(), SceneNode(entity), "TransformLocal", true));

    // 1. Add Component + dirty + Undo/Redo
    harness.scene_manager().set_dirty(false);
    CHECK(inspector.add_component(harness.context(), SceneNode(entity), "PointLight"));
    CHECK(world.any_of<PointLight>(entity));
    CHECK(harness.scene_manager().is_dirty());
    REQUIRE(harness.step(2));

    CHECK(ui::command::execute("edit.undo"));
    CHECK_FALSE(world.any_of<PointLight>(entity));
    CHECK(ui::command::execute("edit.redo"));
    CHECK(world.any_of<PointLight>(entity));

    // 2. Disable / Enable backed by Disabled<T> + Undo/Redo
    harness.scene_manager().set_dirty(false);
    CHECK(inspector.set_component_disabled(harness.context(), SceneNode(entity), "PointLight", true));
    CHECK(world.any_of<Disabled<PointLight>>(entity));
    CHECK(harness.scene_manager().is_dirty());
    REQUIRE(harness.step(2));

    CHECK(ui::command::execute("edit.undo"));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(entity));
    CHECK(ui::command::execute("edit.redo"));
    CHECK(world.any_of<Disabled<PointLight>>(entity));

    // 3. Reset Component + Reset Transform + Undo/Redo
    PointLight default_light{};
    world.get_component<PointLight>(entity).intensity = 999.0f;
    harness.scene_manager().set_dirty(false);
    CHECK(inspector.reset_component(harness.context(), SceneNode(entity), "PointLight"));
    CHECK_EQ(world.get_component<PointLight>(entity).intensity, doctest::Approx(default_light.intensity));
    CHECK(harness.scene_manager().is_dirty());

    world.get_component<TransformLocal>(entity).position = Vector3(10.0f, 20.0f, 30.0f);
    world.get_component<TransformLocal>(entity).scale    = Vector3(2.0f, 3.0f, 4.0f);
    harness.scene_manager().set_dirty(false);
    CHECK(inspector.reset_component(harness.context(), SceneNode(entity), "TransformLocal"));
    CHECK_EQ(world.get_component<TransformLocal>(entity).position, Vector3(0.0f, 0.0f, 0.0f));
    CHECK_EQ(world.get_component<TransformLocal>(entity).scale, Vector3(1.0f, 1.0f, 1.0f));
    CHECK(world.get_component<TransformLocal>(entity).flags.contains(TransformFlag::LOCAL_DIRTY));
    CHECK(harness.scene_manager().is_dirty());

    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<TransformLocal>(entity).position, Vector3(10.0f, 20.0f, 30.0f));

    // 4. Remove Component + Undo restores value & Disabled<T> state
    world.get_component<PointLight>(entity).intensity = 555.0f;
    harness.scene_manager().set_dirty(false);
    CHECK(inspector.remove_component(harness.context(), SceneNode(entity), "PointLight"));
    CHECK_FALSE(world.any_of<PointLight>(entity));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(entity));
    CHECK(harness.scene_manager().is_dirty());
    REQUIRE(harness.step(2));

    CHECK(truth.can_undo());
    CHECK(ui::command::execute("edit.undo"));
    REQUIRE(world.any_of<PointLight>(entity));
    CHECK_EQ(world.get_component<PointLight>(entity).intensity, doctest::Approx(555.0f));
    CHECK(world.any_of<Disabled<PointLight>>(entity));
    REQUIRE(harness.step(2));
}

TEST_CASE("editor::inspector::copy_and_paste_component_values")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world     = harness.world();
    auto& inspector = harness.editor().inspector;

    harness.selection().node = SceneNode{};
    CHECK(ui::command::execute("entity.create_point_light"));
    Entity src = harness.selection().node.entity;
    REQUIRE((src != entt::null));

    harness.selection().node = SceneNode{};
    CHECK(ui::command::execute("entity.create_point_light"));
    Entity dst = harness.selection().node.entity;
    REQUIRE((dst != entt::null));

    // modify src TransformLocal & PointLight and disable PointLight
    world.get_component<TransformLocal>(src).position = Vector3(1.0f, 2.0f, 3.0f);
    world.get_component<PointLight>(src).intensity    = 321.5f;
    CHECK(inspector.set_component_disabled(harness.context(), SceneNode(src), "PointLight", true));

    // copy & paste TransformLocal
    CHECK(inspector.copy_component(harness.context(), SceneNode(src), "TransformLocal"));
    CHECK(inspector.has_copied_component("TransformLocal"));
    CHECK_FALSE(inspector.has_copied_component("PointLight"));

    harness.scene_manager().set_dirty(false);
    CHECK(inspector.paste_component(harness.context(), SceneNode(dst), "TransformLocal"));
    CHECK_EQ(world.get_component<TransformLocal>(dst).position, Vector3(1.0f, 2.0f, 3.0f));
    CHECK(harness.scene_manager().is_dirty());

    // copy & paste PointLight (restores value & Disabled<PointLight> + undoable)
    CHECK(inspector.copy_component(harness.context(), SceneNode(src), "PointLight"));
    CHECK(inspector.has_copied_component("PointLight"));

    harness.scene_manager().set_dirty(false);
    CHECK(inspector.paste_component(harness.context(), SceneNode(dst), "PointLight"));
    CHECK_EQ(world.get_component<PointLight>(dst).intensity, doctest::Approx(321.5f));
    CHECK(world.any_of<Disabled<PointLight>>(dst));
    CHECK(harness.scene_manager().is_dirty());

    CHECK(ui::command::execute("edit.undo"));
    CHECK_NE(world.get_component<PointLight>(dst).intensity, doctest::Approx(321.5f));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(dst));
    REQUIRE(harness.step(2));
}
