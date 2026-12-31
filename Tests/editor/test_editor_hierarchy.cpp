#include <doctest/doctest.h>

#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"
#include "Common/EditorActions.h"

using namespace lyra;
using namespace lyra::testing;

static Vector<Entity> get_child_entities(const World& world, Entity parent)
{
    Vector<Entity> out;
    if (auto children = world.registry.try_get<Children>(parent)) {
        for (auto n : children->nodes) {
            out.push_back(n.entity);
        }
    }
    return out;
}

TEST_CASE("editor::hierarchy::reparenting_cycle_protection_and_sibling_reorder")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();
    auto  root  = harness.scene_manager().get_active()->root;
    REQUIRE((root.entity != entt::null));

    harness.selection().clear();
    Entity a = create_empty_entity(harness.context(), root);
    Entity b = create_empty_entity(harness.context(), root);
    Entity c = create_empty_entity(harness.context(), root);
    world.set_name(SceneNode(a), "NodeA");
    world.set_name(SceneNode(b), "NodeB");
    world.set_name(SceneNode(c), "NodeC");
    REQUIRE(harness.step(2));

    // reparent B under A, then C under B (A -> B -> C)
    Entity b_list[] = {b};
    CHECK(reparent_entities_action(harness.context(), b_list, SceneNode(a)));
    Entity c_list[] = {c};
    CHECK(reparent_entities_action(harness.context(), c_list, SceneNode(b)));
    REQUIRE(harness.step(2));

    CHECK(is_ancestor_of(world, a, c));
    CHECK_EQ(world.get_component<Parent>(b).node.entity, a);
    CHECK_EQ(world.get_component<Parent>(c).node.entity, b);

    // ancestor-cycle protection: cannot reparent A under itself, B, or C
    CHECK_FALSE(can_reparent_entity(harness.context(), a, SceneNode(a)));
    CHECK_FALSE(can_reparent_entity(harness.context(), a, SceneNode(b)));
    CHECK_FALSE(can_reparent_entity(harness.context(), a, SceneNode(c)));
    Entity a_list[] = {a};
    CHECK_FALSE(reparent_entities_action(harness.context(), a_list, SceneNode(c)));
    CHECK_EQ(world.get_component<Parent>(a).node.entity, root.entity);

    // undo reparent C -> returns C to root
    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<Parent>(c).node.entity, root.entity);

    // drop-to-empty-space unparenting: empty SceneNode{} reparents B to active->root
    CHECK(reparent_entities_action(harness.context(), b_list, SceneNode{}));
    CHECK_EQ(world.get_component<Parent>(b).node.entity, root.entity);

    // sibling reordering under a dedicated group
    Entity group = create_empty_entity(harness.context(), root);
    Entity s0    = create_empty_entity(harness.context(), SceneNode(group));
    Entity s1    = create_empty_entity(harness.context(), SceneNode(group));
    Entity s2    = create_empty_entity(harness.context(), SceneNode(group));
    REQUIRE(harness.step(2));

    auto order = get_child_entities(world, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s0);
    CHECK_EQ(order[1], s1);
    CHECK_EQ(order[2], s2);

    // move s2 to front (index 0) -> [s2, s0, s1]
    Entity s2_list[] = {s2};
    CHECK(reparent_entities_action(harness.context(), s2_list, SceneNode(group), 0));
    order = get_child_entities(world, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s2);
    CHECK_EQ(order[1], s0);
    CHECK_EQ(order[2], s1);

    // undo sibling reorder restores [s0, s1, s2]
    CHECK(ui::command::execute("edit.undo"));
    order = get_child_entities(world, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s0);
    CHECK_EQ(order[1], s1);
    CHECK_EQ(order[2], s2);
}

TEST_CASE("editor::hierarchy::multi_selection_and_bulk_operations")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world     = harness.world();
    auto& selection = harness.selection();
    auto& inspector = harness.editor().inspector;
    auto  root      = harness.scene_manager().get_active()->root;

    Entity e1 = create_empty_entity(harness.context(), root);
    Entity e2 = create_empty_entity(harness.context(), root);
    Entity e3 = create_empty_entity(harness.context(), root);
    Entity c1 = create_empty_entity(harness.context(), SceneNode(e1));
    world.set_name(SceneNode(e1), "First");
    world.set_name(SceneNode(e2), "Second");
    world.set_name(SceneNode(e3), "Third");
    world.set_name(SceneNode(c1), "ChildOfFirst");

    // attach non-legacy reflected components + Disabled<T> to test ComponentDescriptor::clone_component duplication
    CHECK(inspector.add_component(harness.context(), SceneNode(e1), "AudioSourceComponent"));
    world.get_component<AudioSourceComponent>(e1).volume = 0.42f;
    CHECK(inspector.set_component_disabled(harness.context(), SceneNode(e1), "AudioSourceComponent", true));
    CHECK(inspector.add_component(harness.context(), SceneNode(e2), "RigidBodyComponent"));
    world.get_component<RigidBodyComponent>(e2).mass = 7.5f;
    REQUIRE(harness.step(2));

    // toggle & range selection
    selection.select_only(e1);
    CHECK_EQ(selection.count(), 1);
    selection.toggle(e3);
    CHECK_EQ(selection.count(), 2);
    CHECK(selection.contains(e1));
    CHECK(selection.contains(e3));

    Entity visible[] = {e1, c1, e2, e3};
    selection.select_only(e1);
    selection.select_range(visible, e3);
    CHECK_EQ(selection.count(), 4);

    // filter_top_level_entities drops c1 because its parent e1 is also selected
    auto top = filter_top_level_entities(world, selection.entities);
    CHECK_EQ(top.size(), 3);
    CHECK(std::find(top.begin(), top.end(), c1) == top.end());

    // bulk duplicate clones reflected components + Disabled<T> + children in one undoable transaction
    CHECK(ui::command::execute("edit.duplicate"));
    CHECK_EQ(selection.count(), 3);

    Entity dup_audio = entt::null;
    Entity dup_rb    = entt::null;
    for (Entity dup : selection.entities) {
        if (world.any_of<AudioSourceComponent>(dup)) dup_audio = dup;
        if (world.any_of<RigidBodyComponent>(dup)) dup_rb = dup;
    }
    REQUIRE((dup_audio != entt::null));
    REQUIRE((dup_rb != entt::null));
    CHECK_EQ(world.get_component<AudioSourceComponent>(dup_audio).volume, doctest::Approx(0.42f));
    CHECK(world.any_of<Disabled<AudioSourceComponent>>(dup_audio));
    CHECK_EQ(world.get_component<RigidBodyComponent>(dup_rb).mass, doctest::Approx(7.5f));
    REQUIRE(world.any_of<Children>(dup_audio));
    CHECK_EQ(world.get_component<Children>(dup_audio).nodes.size(), 1);

    // bulk delete removes all 3 duplicated subtrees in one undoable transaction
    CHECK(ui::command::execute("edit.delete"));
    CHECK(selection.empty());
    CHECK_FALSE(world.registry.valid(dup_audio));
    CHECK_FALSE(world.registry.valid(dup_rb));

    // single undo brings all 3 duplicated subtrees back
    CHECK(ui::command::execute("edit.undo"));
    CHECK(world.registry.view<AudioSourceComponent>().size() == 2);
    CHECK(world.registry.view<RigidBodyComponent>().size() == 2);

    // Ctrl/Cmd+A selects all editable scene entities; Esc deselects
    CHECK(ui::command::execute("edit.select_all"));
    CHECK(selection.count() >= 4);
    CHECK(ui::command::execute("edit.deselect"));
    CHECK(selection.empty());
}

TEST_CASE("editor::hierarchy::expand_collapse_reveal_and_focus_camera")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world     = harness.world();
    auto& hierarchy = harness.editor().hierarchy;
    auto  root      = harness.scene_manager().get_active()->root;

    // build nested chain and place leaf far away
    Entity parent                                      = create_empty_entity(harness.context(), root);
    Entity child                                       = create_empty_entity(harness.context(), SceneNode(parent));
    Entity cube                                        = create_primitive_entity(harness.context(), PrimitiveMeshKind::CUBE, SceneNode(child));
    world.get_component<TransformLocal>(cube).position = Vector3(50.0f, 10.0f, -30.0f);
    world.get_component<TransformLocal>(cube).flags.set(TransformFlag::LOCAL_DIRTY);
    REQUIRE(harness.step(2));

    // collapse all, then reveal deep leaf (auto-expands ancestors and scrolls into view)
    hierarchy.collapse_all();
    REQUIRE(harness.step(1));

    hierarchy.reveal_entity(cube);
    CHECK(hierarchy.has_pending_reveal());
    REQUIRE(harness.step(2));
    CHECK_FALSE(hierarchy.has_pending_reveal());

    // expand all runs cleanly
    hierarchy.expand_all();
    REQUIRE(harness.step(1));

    // double-click focus moves dedicated EditorCamera to frame the distant cube without mutating scene camera
    auto cam_view = world.registry.view<Camera, TransformLocal>();
    REQUIRE(cam_view.begin() != cam_view.end());
    Entity  cam           = *cam_view.begin();
    Vector3 scene_cam_pos = world.get_component<TransformLocal>(cam).position;
    Vector3 old_ed_pos    = harness.editor().scene.get_editor_camera().position;

    CHECK(focus_camera_on_entity(harness.context(), cube));
    Vector3 new_ed_pos = harness.editor().scene.get_editor_camera().position;
    CHECK(glm::distance(old_ed_pos, new_ed_pos) > 10.0f);
    CHECK(glm::distance(new_ed_pos, Vector3(50.0f, 10.0f, -30.0f)) < 10.0f);
    CHECK(glm::distance(world.get_component<TransformLocal>(cam).position, scene_cam_pos) < 1e-4f);
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::hierarchy::visibility_pick_lock_and_type_filtered_search")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& world     = harness.world();
    auto& hierarchy = harness.editor().hierarchy;
    auto& scene_v   = harness.editor().scene;
    auto& tree      = *ctx.services.get<SceneTree*>();
    auto  scripting = ctx.services.try_get<ScriptLayer*>();
    auto  root      = harness.scene_manager().get_active()->root;

    // place editor camera at (3, 0, 5) facing (3, 0, 0) away from default scene origin entities
    scene_v.set_preview_camera(entt::null);
    scene_v.get_editor_camera().set_pose(Vector3(3.0f, 0.0f, 5.0f), 0.0f, 0.0f);

    Entity group = create_empty_entity(ctx, root);
    world.set_name(SceneNode(group), "PropsGroup");

    Entity cube = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE, SceneNode(group));
    world.set_name(SceneNode(cube), "HeroCube");
    world.get_component<TransformLocal>(cube).position = Vector3(3.0f, 0.0f, 0.0f);
    world.get_component<TransformLocal>(cube).flags.set(TransformFlag::LOCAL_DIRTY);

    Entity light = create_point_light_entity(ctx, SceneNode(group));
    world.set_name(SceneNode(light), "KeyLight");
    world.get_component<TransformLocal>(light).position = Vector3(8.0f, 8.0f, 0.0f);
    world.get_component<TransformLocal>(light).flags.set(TransformFlag::LOCAL_DIRTY);
    world.registry.emplace_or_replace<Disabled<PointLight>>(light);

    Entity sun = create_sun_entity(ctx, root);
    world.set_name(SceneNode(sun), "MainSun");
    world.get_component<TransformLocal>(sun).position = Vector3(12.0f, 12.0f, 0.0f);
    world.get_component<TransformLocal>(sun).flags.set(TransformFlag::LOCAL_DIRTY);

    Entity cam = create_camera_entity(ctx, root);
    world.set_name(SceneNode(cam), "ShotCam");
    world.get_component<TransformLocal>(cam).position = Vector3(-12.0f, 12.0f, 0.0f);
    world.get_component<TransformLocal>(cam).flags.set(TransformFlag::LOCAL_DIRTY);

    REQUIRE(harness.step(3));

    // 1. Subtree visibility propagation + lossless Disabled<T> preservation
    hierarchy.set_entity_hidden(world, group, true);
    CHECK(hierarchy.is_entity_hidden(world, group));
    CHECK(hierarchy.is_entity_hidden(world, cube));
    CHECK(hierarchy.is_entity_hidden(world, light));
    CHECK(world.any_of<Disabled<Mesh>>(cube));
    CHECK(world.any_of<Disabled<PointLight>>(light));

    // hidden cube is skipped by ray picking and marquee selection
    harness.selection().clear();
    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == entt::null));

    Vector2 c_pos = scene_v.get_canvas().get_screen_pos();
    Vector2 c_ext = scene_v.get_canvas().get_extent();
    auto    hits  = scene_v.select_entities_in_rect(ctx, c_pos, c_pos + c_ext, false);
    CHECK(std::find(hits.begin(), hits.end(), cube) == hits.end());

    // unhiding restores cube mesh while preserving pre-existing Disabled<PointLight>
    hierarchy.set_entity_hidden(world, group, false);
    CHECK_FALSE(hierarchy.is_entity_hidden(world, cube));
    CHECK_FALSE(world.any_of<Disabled<Mesh>>(cube));
    CHECK(world.any_of<Disabled<PointLight>>(light));

    // 2. Pick-lock subtree propagation blocks picking & marquee, unlock restores picking
    hierarchy.set_entity_locked(group, true);
    CHECK(hierarchy.is_entity_locked(world, group));
    CHECK(hierarchy.is_entity_locked(world, cube));

    harness.selection().clear();
    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == entt::null));

    hits = scene_v.select_entities_in_rect(ctx, c_pos, c_pos + c_ext, false);
    CHECK(std::find(hits.begin(), hits.end(), cube) == hits.end());

    hierarchy.unlock_all();
    CHECK_FALSE(hierarchy.is_entity_locked(world, cube));

    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == cube));

    // 3. Component/type-filtered search (t:Light, t:Camera, t:Mesh, t:Sun, combined name + type)
    CHECK(hierarchy.entity_matches_filter(world, light, "t:Light", scripting));
    CHECK(hierarchy.entity_matches_filter(world, sun, "t:Light", scripting));
    CHECK(hierarchy.entity_matches_filter(world, sun, "t:Sun", scripting));
    CHECK_FALSE(hierarchy.entity_matches_filter(world, cube, "t:Light", scripting));
    CHECK(hierarchy.entity_matches_filter(world, cam, "t:Camera", scripting));
    CHECK(hierarchy.entity_matches_filter(world, cube, "t:Mesh", scripting));
    CHECK(hierarchy.entity_matches_filter(world, light, "t:Light key", scripting));
    CHECK_FALSE(hierarchy.entity_matches_filter(world, sun, "t:Light key", scripting));

    // parent subtree matches when descendant matches type filter
    auto group_idx = tree.find_node(group);
    REQUIRE((group_idx != SceneTree::INVALID_NODE));
    CHECK(HierarchyView::subtree_matches_filter(world, tree, group_idx, "t:Mesh", scripting));
    CHECK(HierarchyView::subtree_matches_filter(world, tree, group_idx, "t:PointLight", scripting));
    CHECK_FALSE(HierarchyView::subtree_matches_filter(world, tree, group_idx, "t:Camera", scripting));

    // t:hidden and t:locked filters + gizmo suppression & destroyed-entity pruning
    harness.selection().select_only(cube);
    REQUIRE(harness.step(2));
    CHECK(scene_v.is_gizmo_drawn());

    hierarchy.toggle_entity_locked(cube);
    REQUIRE(harness.step(2));
    CHECK_FALSE(scene_v.is_gizmo_drawn());
    hierarchy.toggle_entity_locked(cube);
    REQUIRE(harness.step(2));
    CHECK(scene_v.is_gizmo_drawn());

    hierarchy.toggle_entity_hidden(world, sun);
    hierarchy.toggle_entity_locked(cam);
    CHECK(hierarchy.entity_matches_filter(world, sun, "t:hidden", scripting));
    CHECK_FALSE(hierarchy.entity_matches_filter(world, cam, "t:hidden", scripting));
    CHECK(hierarchy.entity_matches_filter(world, cam, "t:locked", scripting));

    // destroying a hidden/locked entity prunes stale entries cleanly on next update
    world.destroy_tree(SceneNode(cam));
    REQUIRE(harness.step(2));
    CHECK_EQ(hierarchy.locked_count(), 0u);

    hierarchy.unhide_all(world);
    hierarchy.unlock_all();
    CHECK_EQ(hierarchy.hidden_count(), 0u);
    REQUIRE(harness.step(1));
}
