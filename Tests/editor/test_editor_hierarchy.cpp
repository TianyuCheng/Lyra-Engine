#include <chrono>

#include <doctest/doctest.h>

#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "TargetLink.h"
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

static Vector<Entity> get_scene_tree_children(const SceneTree& tree, Entity parent)
{
    Vector<Entity> out;
    auto           p_idx = tree.find_node(parent);
    if (p_idx == SceneTree::INVALID_NODE) {
        return out;
    }
    auto c_idx = tree.at(p_idx).first_child;
    while (c_idx != SceneTree::INVALID_NODE) {
        out.push_back(tree.at(c_idx).entity);
        c_idx = tree.at(c_idx).next_sibling;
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
    auto&  tree  = *harness.context().services.get<SceneTree*>();
    Entity group = create_empty_entity(harness.context(), root);
    world.set_name(SceneNode(group), "OrderedGroup");
    Entity s0 = create_empty_entity(harness.context(), SceneNode(group));
    Entity s1 = create_empty_entity(harness.context(), SceneNode(group));
    Entity s2 = create_empty_entity(harness.context(), SceneNode(group));
    world.set_name(SceneNode(s0), "Sib0");
    world.set_name(SceneNode(s1), "Sib1");
    world.set_name(SceneNode(s2), "Sib2");
    REQUIRE(harness.step(2));

    auto order      = get_child_entities(world, group);
    auto tree_order = get_scene_tree_children(tree, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s0);
    CHECK_EQ(order[1], s1);
    CHECK_EQ(order[2], s2);
    CHECK_EQ(tree_order, order);

    // move s2 to front (index 0) -> [s2, s0, s1] in BOTH Children and SceneTree (H1)
    Entity s2_list[] = {s2};
    CHECK(reparent_entities_action(harness.context(), s2_list, SceneNode(group), 0));
    order      = get_child_entities(world, group);
    tree_order = get_scene_tree_children(tree, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s2);
    CHECK_EQ(order[1], s0);
    CHECK_EQ(order[2], s1);
    CHECK_EQ(tree_order, order);

    // verify serialized SceneAsset preserves exact reordered sibling sequence
    SceneAsset serialized     = harness.scene_manager().serialize();
    bool       checked_serial = false;
    for (const auto& sn : serialized.nodes) {
        if (sn.name == "OrderedGroup") {
            REQUIRE_EQ(sn.children.size(), 3);
            CHECK_EQ(serialized.nodes[sn.children[0]].name, "Sib2");
            CHECK_EQ(serialized.nodes[sn.children[1]].name, "Sib0");
            CHECK_EQ(serialized.nodes[sn.children[2]].name, "Sib1");
            checked_serial = true;
            break;
        }
    }
    CHECK(checked_serial);

    // undo sibling reorder restores [s0, s1, s2] in BOTH Children and SceneTree
    CHECK(ui::command::execute("edit.undo"));
    order      = get_child_entities(world, group);
    tree_order = get_scene_tree_children(tree, group);
    REQUIRE_EQ(order.size(), 3);
    CHECK_EQ(order[0], s0);
    CHECK_EQ(order[1], s1);
    CHECK_EQ(order[2], s2);
    CHECK_EQ(tree_order, order);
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

    auto render_world = ctx.services.try_get<RenderWorld*>();
    REQUIRE(render_world != nullptr);

    auto scene_contains_mesh = [&](Entity e) -> bool {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.instance_id == id) return true;
        }
        return false;
    };
    CHECK(scene_contains_mesh(cube));
    // Pre-existing Disabled<PointLight> is excluded from RenderScene local_lights (H3)
    CHECK_EQ(render_world->get_scene().local_lights.size(), 0u);

    // 1. Subtree editor visibility excludes cube from RenderScene & picking WITHOUT mutating Disabled<T> (H3)
    hierarchy.set_entity_hidden(world, group, true);
    REQUIRE(harness.step(2));
    CHECK(hierarchy.is_entity_hidden(world, group));
    CHECK(hierarchy.is_entity_hidden(world, cube));
    CHECK(hierarchy.is_entity_hidden(world, light));
    CHECK_FALSE(world.any_of<Disabled<Mesh>>(cube));
    CHECK(world.any_of<Disabled<PointLight>>(light));
    CHECK_FALSE(scene_contains_mesh(cube));

    // hidden cube is skipped by ray picking and marquee selection
    harness.selection().clear();
    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == entt::null));

    Vector2 c_pos = scene_v.get_canvas().get_screen_pos();
    Vector2 c_ext = scene_v.get_canvas().get_extent();
    auto    hits  = scene_v.select_entities_in_rect(ctx, c_pos, c_pos + c_ext, false);
    CHECK(std::find(hits.begin(), hits.end(), cube) == hits.end());

    // unhiding restores cube in RenderScene while preserving pre-existing Disabled<PointLight>
    hierarchy.set_entity_hidden(world, group, false);
    REQUIRE(harness.step(2));
    CHECK_FALSE(hierarchy.is_entity_hidden(world, cube));
    CHECK_FALSE(world.any_of<Disabled<Mesh>>(cube));
    CHECK(world.any_of<Disabled<PointLight>>(light));
    CHECK(scene_contains_mesh(cube));

    // Authored Disabled<Mesh> independently removes cube from RenderScene (and re-enabling restores it)
    world.registry.emplace_or_replace<Disabled<Mesh>>(cube);
    REQUIRE(harness.step(2));
    CHECK_FALSE(scene_contains_mesh(cube));
    world.registry.remove<Disabled<Mesh>>(cube);
    REQUIRE(harness.step(2));
    CHECK(scene_contains_mesh(cube));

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

TEST_CASE("editor::hierarchy::multi_reparent_undo_redo_and_visibility_propagation")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto& tree         = *ctx.services.get<SceneTree*>();
    auto& hierarchy    = harness.editor().hierarchy;
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    auto  root         = harness.scene_manager().get_active()->root;
    REQUIRE((root.entity != entt::null));
    REQUIRE(render_world != nullptr);

    // 1. R1 regression: reparent noncontiguous siblings [A, C] from [A, B, C, D] to another parent, then Undo & Redo
    Entity src_parent = create_empty_entity(ctx, root);
    Entity dst_parent = create_empty_entity(ctx, root);
    world.set_name(SceneNode(src_parent), "SrcParent");
    world.set_name(SceneNode(dst_parent), "DstParent");

    Entity a = create_empty_entity(ctx, SceneNode(src_parent));
    Entity b = create_empty_entity(ctx, SceneNode(src_parent));
    Entity c = create_empty_entity(ctx, SceneNode(src_parent));
    Entity d = create_empty_entity(ctx, SceneNode(src_parent));
    world.set_name(SceneNode(a), "SibA");
    world.set_name(SceneNode(b), "SibB");
    world.set_name(SceneNode(c), "SibC");
    world.set_name(SceneNode(d), "SibD");
    REQUIRE(harness.step(2));

    Vector<Entity> initial_order = {a, b, c, d};
    CHECK_EQ(get_child_entities(world, src_parent), initial_order);
    CHECK_EQ(get_scene_tree_children(tree, src_parent), initial_order);

    Entity noncontig[] = {a, c};
    REQUIRE(reparent_entities_action(ctx, noncontig, SceneNode(dst_parent)));
    CHECK_EQ(get_child_entities(world, src_parent), (Vector<Entity>{b, d}));
    CHECK_EQ(get_scene_tree_children(tree, src_parent), (Vector<Entity>{b, d}));
    CHECK_EQ(get_child_entities(world, dst_parent), (Vector<Entity>{a, c}));
    CHECK_EQ(get_scene_tree_children(tree, dst_parent), (Vector<Entity>{a, c}));

    // Undo must restore exact [A, B, C, D] order in BOTH Children and SceneTree
    REQUIRE(ui::command::execute("edit.undo"));
    CHECK_EQ(get_child_entities(world, src_parent), initial_order);
    CHECK_EQ(get_scene_tree_children(tree, src_parent), initial_order);
    CHECK(get_child_entities(world, dst_parent).empty());
    CHECK(get_scene_tree_children(tree, dst_parent).empty());

    // Redo must re-apply exact [B, D] and [A, C]
    REQUIRE(ui::command::execute("edit.redo"));
    CHECK_EQ(get_child_entities(world, src_parent), (Vector<Entity>{b, d}));
    CHECK_EQ(get_scene_tree_children(tree, src_parent), (Vector<Entity>{b, d}));
    CHECK_EQ(get_child_entities(world, dst_parent), (Vector<Entity>{a, c}));
    CHECK_EQ(get_scene_tree_children(tree, dst_parent), (Vector<Entity>{a, c}));

    // Undo back to [A, B, C, D], then test same-parent noncontiguous reorder ([B, D] -> front)
    REQUIRE(ui::command::execute("edit.undo"));
    CHECK_EQ(get_child_entities(world, src_parent), initial_order);

    Entity reorder_pair[] = {b, d};
    REQUIRE(reparent_entities_action(ctx, reorder_pair, SceneNode(src_parent), 0));
    Vector<Entity> reordered = get_child_entities(world, src_parent);
    CHECK_EQ(get_scene_tree_children(tree, src_parent), reordered);
    REQUIRE(ui::command::execute("edit.undo"));
    CHECK_EQ(get_child_entities(world, src_parent), initial_order);
    CHECK_EQ(get_scene_tree_children(tree, src_parent), initial_order);
    REQUIRE(ui::command::execute("edit.redo"));
    CHECK_EQ(get_child_entities(world, src_parent), reordered);
    CHECK_EQ(get_scene_tree_children(tree, src_parent), reordered);

    // 2. R5 regression: editor visibility propagates across create, reparent, unparent & destroy even when panel is closed
    auto scene_contains_mesh = [&](Entity e) -> bool {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.instance_id == id) return true;
        }
        return false;
    };

    Entity hidden_group = create_empty_entity(ctx, root);
    world.set_name(SceneNode(hidden_group), "HiddenGroup");
    Entity visible_cube = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE, root);
    world.set_name(SceneNode(visible_cube), "MovingCube");
    REQUIRE(harness.step(3));
    CHECK(scene_contains_mesh(visible_cube));

    // Hide parent and close Hierarchy panel to ensure observer-driven propagation works independently
    hierarchy.set_entity_hidden(world, hidden_group, true);
    harness.editor().panel_visibility.show_hierarchy = false;
    REQUIRE(harness.step(2));

    // Creating a new mesh child directly under hidden_group must hide it in RenderWorld immediately
    Entity created_child = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE, SceneNode(hidden_group));
    REQUIRE(harness.step(3));
    CHECK(hierarchy.is_entity_hidden(world, created_child));
    CHECK_FALSE(scene_contains_mesh(created_child));

    // Reparenting an existing visible mesh INTO hidden_group must remove it from RenderScene
    Entity move_list[] = {visible_cube};
    REQUIRE(reparent_entities_action(ctx, move_list, SceneNode(hidden_group)));
    REQUIRE(harness.step(2));
    CHECK(hierarchy.is_entity_hidden(world, visible_cube));
    CHECK_FALSE(scene_contains_mesh(visible_cube));

    // Moving visible_cube back OUT of hidden_group must restore it in RenderScene
    REQUIRE(reparent_entities_action(ctx, move_list, root));
    REQUIRE(harness.step(2));
    CHECK_FALSE(hierarchy.is_entity_hidden(world, visible_cube));
    CHECK(scene_contains_mesh(visible_cube));

    // Destroying a hidden descendant cleans up without leaving stale visibility state
    world.destroy_tree(SceneNode(created_child));
    REQUIRE(harness.step(2));

    hierarchy.unhide_all(world);
    harness.editor().panel_visibility.show_hierarchy = true;
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::hierarchy::wide_sibling_construction_scalability")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(2));

    auto& world = harness.world();
    auto& tree  = *harness.context().services.get<SceneTree*>();
    auto  root  = harness.scene_manager().get_active()->root;
    REQUIRE((root.entity != entt::null));

    auto build_and_verify = [&](usize count, double max_ms) {
        Entity parent = world.create("WideParent");
        world.add_child(root, SceneNode(parent));

        auto           t0 = std::chrono::steady_clock::now();
        Vector<Entity> expected;
        expected.reserve(count);
        for (usize i = 0; i < count; ++i) {
            Entity child = world.create("WideChild");
            world.add_child(SceneNode(parent), SceneNode(child));
            expected.push_back(child);
        }
        auto   t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        auto ecs_children  = get_child_entities(world, parent);
        auto tree_children = get_scene_tree_children(tree, parent);
        REQUIRE_EQ(ecs_children.size(), count);
        REQUIRE_EQ(tree_children.size(), count);
        CHECK_EQ(ecs_children.front(), expected.front());
        CHECK_EQ(ecs_children.back(), expected.back());
        CHECK_EQ(tree_children.front(), expected.front());
        CHECK_EQ(tree_children.back(), expected.back());
        CHECK_EQ(tree_children[count / 2], expected[count / 2]);
        CHECK_LT(ms, max_ms);

        world.destroy_tree(SceneNode(parent));
    };

    // S1 regression: O(1) tail append / O(N) total construction (was O(N^3))
    build_and_verify(1000u, 1500.0);
    build_and_verify(10000u, 5000.0);
}

TEST_CASE("editor::hierarchy::detach_visibility_bulk_rebuild_and_cached_search")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto& tree         = *ctx.services.get<SceneTree*>();
    auto& hierarchy    = harness.editor().hierarchy;
    auto& scene_v      = harness.editor().scene;
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    auto  root         = harness.scene_manager().get_active()->root;
    REQUIRE((root.entity != entt::null));
    REQUIRE(render_world != nullptr);

    auto scene_contains_mesh = [&](Entity e) -> bool {
        const uint id = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.instance_id == id) return true;
        }
        return false;
    };

    // 1. M3 regression: pure detach from a hidden parent (no subsequent attach) refreshes RenderWorld & picking even with panel closed
    scene_v.set_preview_camera(entt::null);
    scene_v.get_editor_camera().set_pose(Vector3(0.0f, 0.0f, 6.0f), 0.0f, 0.0f);

    Entity hidden_parent                                        = create_empty_entity(ctx, root);
    Entity detached_cube                                        = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE, SceneNode(hidden_parent));
    world.get_component<TransformLocal>(detached_cube).position = Vector3(0.0f, 0.0f, 0.0f);
    world.get_component<TransformLocal>(detached_cube).flags.set(TransformFlag::LOCAL_DIRTY);
    REQUIRE(harness.step(3));
    CHECK(scene_contains_mesh(detached_cube));

    hierarchy.set_entity_hidden(world, hidden_parent, true);
    harness.editor().panel_visibility.show_hierarchy = false;
    REQUIRE(harness.step(2));
    CHECK(hierarchy.is_entity_hidden(world, detached_cube));
    CHECK_FALSE(scene_contains_mesh(detached_cube));

    // Pure detach (removes Parent without attaching to any new parent)
    world.del_child(SceneNode(hidden_parent), SceneNode(detached_cube));
    REQUIRE(harness.step(2));
    CHECK_FALSE(hierarchy.is_entity_hidden(world, detached_cube));
    CHECK(scene_contains_mesh(detached_cube));

    // Picking agrees with rendering after pure detach
    harness.selection().clear();
    harness.click_at(harness.scene_canvas_center(), MouseButton::LEFT);
    REQUIRE(harness.step(2));
    CHECK_EQ(harness.selection().node.entity, detached_cube);

    hierarchy.unhide_all(world);
    harness.editor().panel_visibility.show_hierarchy = true;

    // 2. M4 regression: pre-creating 1,000 & 10,000 entities BEFORE attaching + SceneTree::rebuild() scales linearly
    auto test_precreated_and_rebuild = [&](usize count, double max_ms) {
        Entity parent = world.create("BulkParent");
        world.add_child(root, SceneNode(parent));

        Vector<Entity> precreated;
        precreated.reserve(count);
        for (usize i = 0; i < count; ++i) {
            precreated.push_back(world.create("PreEntity"));
        }

        auto t0 = std::chrono::steady_clock::now();
        {
            SceneTree::BatchGuard batch(tree);
            for (Entity e : precreated) {
                world.add_child(SceneNode(parent), SceneNode(e));
            }
        }
        tree.rebuild();
        auto   t1 = std::chrono::steady_clock::now();
        double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

        auto ecs_order  = get_child_entities(world, parent);
        auto tree_order = get_scene_tree_children(tree, parent);
        REQUIRE_EQ(ecs_order.size(), count);
        REQUIRE_EQ(tree_order.size(), count);
        CHECK_EQ(ecs_order, precreated);
        CHECK_EQ(tree_order, precreated);
        CHECK_LT(ms, max_ms);

        world.destroy_tree(SceneNode(parent));
    };

    test_precreated_and_rebuild(1000u, 1500.0);
    test_precreated_and_rebuild(10000u, 5000.0);

    // 3. S2 regression: deep hierarchy (150 levels) with 1 matching leaf computes search in 1 O(N) pass and caches idle frames
    Entity cursor = root.entity;
    for (int depth = 0; depth < 150; ++depth) {
        Entity next = world.create("ChainNode_" + std::to_string(depth));
        world.add_child(SceneNode(cursor), SceneNode(next));
        cursor = next;
    }
    world.set_name(SceneNode(cursor), "UniqueDeepLeafTarget");
    REQUIRE(harness.step(1));

    hierarchy.set_search_filter("UniqueDeepLeafTarget");
    REQUIRE(harness.step(1));
    const usize first_frame_visits = hierarchy.get_last_search_visit_count();
    CHECK_GT(first_frame_visits, 0u);
    CHECK_LT(first_frame_visits, 250u); // linear O(N), NOT quadratic 11,000+

    // Subsequent idle frames perform 0 search traversal visits (cached)
    REQUIRE(harness.step(5));
    CHECK_EQ(hierarchy.get_last_search_visit_count(), 0u);

    // Renaming a node invalidates the cache and triggers exactly one fresh O(N) traversal
    world.set_name(SceneNode(cursor), "RenamedDeepLeaf");
    REQUIRE(harness.step(1));
    CHECK_GT(hierarchy.get_last_search_visit_count(), 0u);
    CHECK_LT(hierarchy.get_last_search_visit_count(), 250u);

    hierarchy.set_search_filter("t:camera");
    REQUIRE(harness.step(1));
    auto verify_refresh = [&] {
        auto before = hierarchy.get_total_search_visit_count();
        REQUIRE(harness.step(1));
        CHECK_EQ(hierarchy.get_total_search_visit_count() - before, first_frame_visits);
        REQUIRE(harness.step(2));
        CHECK_EQ(hierarchy.get_total_search_visit_count() - before, first_frame_visits);
    };
    auto& truth = harness.editor().session.truth;
    truth.begin_modify_component(world, cursor, "Camera", nullptr, "Add camera");
    world.registry.emplace<Camera>(cursor);
    truth.end_modify(world, cursor);
    verify_refresh();
    REQUIRE(truth.undo(ctx));
    CHECK_FALSE(world.any_of<Camera>(cursor));
    verify_refresh();
    REQUIRE(truth.redo(ctx));
    CHECK(world.any_of<Camera>(cursor));
    verify_refresh();
    world.registry.remove<Camera>(cursor);
    verify_refresh();

    hierarchy.set_search_filter("t:targetlink");
    REQUIRE(harness.step(1));
    world.registry.emplace<TargetLink>(cursor);
    verify_refresh();
    world.registry.remove<TargetLink>(cursor);
    verify_refresh();

    hierarchy.set_search_filter("");
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::hierarchy::serialized_scene_load_scales_with_width")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));
    auto& sm      = harness.scene_manager();
    auto& world   = harness.world();
    auto& tree    = *harness.context().services.get<SceneTree*>();
    auto  measure = [&](int count, double& elapsed) {
        REQUIRE(sm.create("Wide", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
        auto root = sm.get_active()->root;
        {
            SceneTree::BatchGuard batch(tree);
            for (int i = 0; i < count; ++i)
                world.add_child(root, SceneNode(world.create("Node" + std::to_string(i))));
        }
        Path file("app://Wide" + std::to_string(count) + ".scene");
        REQUIRE(sm.save(file).has_value());
        REQUIRE(sm.create("Blank", SceneTemplate::EMPTY) != INVALID_SCENE_INSTANCE);
        auto start = std::chrono::steady_clock::now();
        REQUIRE(sm.load(file, LoadMode::SINGLE).has_value());
        elapsed     = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        auto loaded = sm.get_active()->root;
        REQUIRE(world.any_of<Children>(loaded));
        auto ecs_order  = get_child_entities(world, loaded.entity);
        auto tree_order = get_scene_tree_children(tree, loaded.entity);
        REQUIRE_EQ(ecs_order.size(), static_cast<usize>(count));
        REQUIRE_EQ(tree_order.size(), static_cast<usize>(count));
        CHECK_EQ(tree_order, ecs_order);
        for (int i = 0; i < count; ++i) {
            CHECK_EQ(world.get_component<NodeName>(ecs_order[static_cast<usize>(i)]).name, "Node" + std::to_string(i));
        }
    };
    double small = 0, large = 0;
    measure(1000, small);
    measure(10000, large);
    MESSAGE("Serialized load ms for 1k and 10k children ", small, ", ", large);
    CHECK_LT(large, 30.0 * small + 50.0);
}
