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

    auto& truth = harness.editor().session.truth;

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

    auto& truth = harness.editor().session.truth;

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

    auto& truth = harness.editor().session.truth;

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

    auto& truth     = harness.editor().session.truth;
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

TEST_CASE("editor::undo::multi_sibling_and_nested_subtree_order_preservation")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& truth = harness.editor().session.truth;
    auto& tree  = *ctx.services.get<SceneTree*>();
    auto  root  = harness.scene_manager().get_active()->root;
    REQUIRE((root.entity != entt::null));

    // Create parent with 4 ordered children [A, B, C, D] and nested children under B: [B0, B1, B2]
    Entity parent = world.create("GroupParent");
    world.add_child(root, SceneNode(parent));
    Entity a = world.create("ChildA");
    Entity b = world.create("ChildB");
    Entity c = world.create("ChildC");
    Entity d = world.create("ChildD");
    world.add_child(SceneNode(parent), SceneNode(a));
    world.add_child(SceneNode(parent), SceneNode(b));
    world.add_child(SceneNode(parent), SceneNode(c));
    world.add_child(SceneNode(parent), SceneNode(d));

    Entity b0 = world.create("NestedB0");
    Entity b1 = world.create("NestedB1");
    Entity b2 = world.create("NestedB2");
    world.add_child(SceneNode(b), SceneNode(b0));
    world.add_child(SceneNode(b), SceneNode(b1));
    world.add_child(SceneNode(b), SceneNode(b2));
    REQUIRE(harness.step(2));

    auto collect_child_names = [&](Entity p) -> Vector<String> {
        Vector<String> names;
        if (auto ch = world.registry.try_get<Children>(p)) {
            for (auto n : ch->nodes) {
                names.push_back(world.get_component<NodeName>(n.entity).name);
            }
        }
        return names;
    };
    auto collect_tree_names = [&](Entity p) -> Vector<String> {
        Vector<String> names;
        auto           idx = tree.find_node(p);
        REQUIRE_NE(idx, SceneTree::INVALID_NODE);
        for (auto ci = tree.at(idx).first_child; ci != SceneTree::INVALID_NODE; ci = tree.at(ci).next_sibling) {
            names.push_back(world.get_component<NodeName>(tree.at(ci).entity).name);
        }
        return names;
    };

    // 1. Destroy entire parent subtree (4 siblings + 3 nested siblings) and Undo -> exact order restored (H2)
    truth.destroy_subtree_recorded(world, parent, "Delete GroupParent");
    CHECK((find_entity_by_name(world, "GroupParent") == entt::null));

    REQUIRE(ui::command::execute("edit.undo"));
    Entity restored_parent = find_entity_by_name(world, "GroupParent");
    REQUIRE((restored_parent != entt::null));

    Vector<String> expected_top    = {"ChildA", "ChildB", "ChildC", "ChildD"};
    Vector<String> expected_nested = {"NestedB0", "NestedB1", "NestedB2"};
    CHECK_EQ(collect_child_names(restored_parent), expected_top);
    CHECK_EQ(collect_tree_names(restored_parent), expected_top);

    Entity restored_b = find_entity_by_name(world, "ChildB");
    REQUIRE((restored_b != entt::null));
    CHECK_EQ(collect_child_names(restored_b), expected_nested);
    CHECK_EQ(collect_tree_names(restored_b), expected_nested);

    // 2. Delete noncontiguous siblings (ChildA @ 0 and ChildC @ 2) in one transaction and Undo
    Entity cur_a = find_entity_by_name(world, "ChildA");
    Entity cur_c = find_entity_by_name(world, "ChildC");
    REQUIRE((cur_a != entt::null));
    REQUIRE((cur_c != entt::null));
    {
        ScopedTransaction tx(truth, "Delete Noncontiguous");
        truth.destroy_subtree_recorded(world, cur_a, "Delete A");
        truth.destroy_subtree_recorded(world, cur_c, "Delete C");
    }
    CHECK_EQ(collect_child_names(restored_parent), Vector<String>{"ChildB", "ChildD"});

    REQUIRE(ui::command::execute("edit.undo"));
    CHECK_EQ(collect_child_names(restored_parent), expected_top);
    CHECK_EQ(collect_tree_names(restored_parent), expected_top);
}

TEST_CASE("editor::undo::component_deltas_and_memory_bounded_history")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& truth = harness.editor().session.truth;
    auto& sm    = harness.scene_manager();
    auto  root  = sm.get_active()->root;
    REQUIRE((root.entity != entt::null));

    // 1. S3 regression: begin_modify_component records a component delta without scanning or copying unrelated components
    Entity e = world.create("DeltaTarget");
    world.add_child(root, SceneNode(e));
    world.add_component<PointLight>(SceneNode(e), PointLight{.intensity = 100.0f});
    world.add_component<SpotLight>(SceneNode(e), SpotLight{.intensity = 200.0f});
    world.add_component<Cloudscape>(SceneNode(e), Cloudscape{.coverage = 0.5f});

    truth.reset_metrics();
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit PointLight");
    world.get_component<PointLight>(e).intensity = 555.0f;
    truth.end_modify(world, e);

    // Zero full-entity captures; copied payload bytes strictly equal before + after PointLight (independent of SpotLight/Cloudscape!)
    CHECK_EQ(truth.capture_entity_count(), 0u);
    CHECK_EQ(truth.copied_payload_bytes(), 2u * sizeof(PointLight));

    // Mutate unrelated component outside history, then Undo/Redo PointLight -> unrelated SpotLight MUST be preserved!
    world.get_component<SpotLight>(e).intensity = 999.0f;
    REQUIRE(truth.undo(ctx));
    CHECK_EQ(world.get_component<PointLight>(e).intensity, doctest::Approx(100.0f));
    CHECK_EQ(world.get_component<SpotLight>(e).intensity, doctest::Approx(999.0f));

    // Returning to the original value must preserve the redo branch, disabled state, and clean dirty flag.
    sm.set_dirty(false);
    auto count = truth.undo_count();
    for (auto type : {"PointLight", "TransformLocal"}) {
        truth.begin_modify_component(world, e, type, nullptr, "Unchanged");
        CHECK_FALSE(truth.end_modify(world, e));
        CHECK_EQ(truth.undo_count(), count);
    }
    // Disabled<TransformLocal> no-op must preserve both Disabled<TransformLocal> and the redo stack.
    world.registry.emplace<Disabled<TransformLocal>>(e);
    truth.begin_modify_component(world, e, "TransformLocal", make_component_snapshot(world.get_component<TransformLocal>(e)), "No-op Disabled Transform");
    CHECK_FALSE(truth.end_modify(world, e));
    CHECK(world.any_of<Disabled<TransformLocal>>(e));
    CHECK_EQ(truth.undo_count(), count);
    CHECK(truth.can_redo());
    CHECK_FALSE(sm.is_dirty());
    world.registry.remove<Disabled<TransformLocal>>(e);

    // ComponentEditSession no-op (single & multi) must preserve redo and keep scene clean.
    {
        ComponentEditSession edit_session;
        edit_session.begin_single(ctx, world, e, "TransformLocal", make_component_snapshot(world.get_component<TransformLocal>(e)), "No-op Single", false);
        CHECK_EQ(truth.undo_count(), count);
        CHECK(truth.can_redo());
        CHECK_FALSE(sm.is_dirty());

        Entity e2 = world.create("DeltaTarget2");
        world.add_child(root, SceneNode(e2));
        Entity pair[] = {e, e2};
        edit_session.begin_transforms(ctx, world, pair, "No-op Multi Transform");
        edit_session.flush(ctx, world);
        CHECK_EQ(truth.undo_count(), count);
        CHECK(truth.can_redo());
        CHECK_FALSE(sm.is_dirty());
        world.destroy_tree(SceneNode(e2));
    }

    REQUIRE(truth.redo(ctx));
    CHECK_EQ(world.get_component<PointLight>(e).intensity, doctest::Approx(555.0f));
    CHECK_EQ(world.get_component<SpotLight>(e).intensity, doctest::Approx(999.0f));

    // 2. S4 regression: memory-bounded history eviction, redo branching, saved checkpoint invalidation, and oversized tx
    truth.reset();
    truth.mark_saved();
    CHECK(truth.is_at_saved_state());

    // Measure size of one single PointLight delta transaction
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit 1");
    world.get_component<PointLight>(e).intensity = 10.0f;
    truth.end_modify(world, e);
    const usize single_tx_bytes = truth.retained_memory_bytes();
    REQUIRE_GT(single_tx_bytes, 0u);

    // Set budget to hold at most 2 delta transactions
    truth.set_max_history_bytes(single_tx_bytes * 2u + 32u);
    truth.mark_saved(); // saved at cursor == 1
    CHECK(truth.is_at_saved_state());

    // Commit Edit 2 -> fits (2 txs, saved_cursor still valid at 1)
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit 2");
    world.get_component<PointLight>(e).intensity = 20.0f;
    truth.end_modify(world, e);
    CHECK_EQ(truth.history_size(), 2u);
    CHECK_LE(truth.retained_memory_bytes(), truth.max_history_bytes());

    // Undo Edit 2 (back to saved state), then branch with Edit 2b -> redo bytes reclaimed cleanly
    REQUIRE(truth.undo(ctx));
    CHECK(truth.is_at_saved_state());
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit 2b");
    world.get_component<PointLight>(e).intensity = 25.0f;
    truth.end_modify(world, e);
    CHECK_EQ(truth.history_size(), 2u);
    CHECK_LE(truth.retained_memory_bytes(), truth.max_history_bytes());

    // Commit Edit 3 & Edit 4 -> evicts Edit 1 & Edit 2b past saved_cursor (invalidating saved checkpoint!)
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit 3");
    world.get_component<PointLight>(e).intensity = 30.0f;
    truth.end_modify(world, e);
    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Edit 4");
    world.get_component<PointLight>(e).intensity = 40.0f;
    truth.end_modify(world, e);
    CHECK_LE(truth.retained_memory_bytes(), truth.max_history_bytes());
    CHECK_LE(truth.history_size(), 2u);
    CHECK_FALSE(truth.is_at_saved_state());
    CHECK(sm.is_dirty());

    // Oversized transaction exceeds entire budget -> prior history evicted, saved checkpoint invalidated, memory stays <= budget
    truth.set_max_history_bytes(single_tx_bytes / 2u);
    CHECK_EQ(truth.history_size(), 0u);
    CHECK_EQ(truth.retained_memory_bytes(), 0u);

    truth.begin_modify_component(world, e, "PointLight", make_ref<PointLight>(world.get_component<PointLight>(e)), "Oversized Edit");
    world.get_component<PointLight>(e).intensity = 50.0f;
    truth.end_modify(world, e);
    CHECK_EQ(truth.history_size(), 0u);
    CHECK_LE(truth.retained_memory_bytes(), truth.max_history_bytes());
    CHECK_FALSE(truth.is_at_saved_state());
    CHECK(sm.is_dirty());
}

TEST_CASE("editor::undo::trim_redo_chain_and_dynamic_payload")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));
    auto&  world = harness.world();
    auto&  truth = harness.editor().session.truth;
    auto&  ctx   = harness.context();
    Entity e     = world.create("History");
    world.registry.emplace<PointLight>(e);
    for (int i = 1; i <= 4; ++i) {
        truth.begin_modify_component(world, e, "PointLight", nullptr, "Edit");
        world.get_component<PointLight>(e).intensity = float(i);
        truth.end_modify(world, e);
    }
    truth.mark_saved();
    for (int i = 0; i < 3; ++i)
        REQUIRE(truth.undo(ctx));
    truth.set_max_history(2);
    REQUIRE(truth.redo(ctx));
    CHECK_EQ(world.get_component<PointLight>(e).intensity, 2.f);
    CHECK_FALSE(truth.is_at_saved_state());
    truth.reset();
    auto& skin = world.registry.emplace<SkinnedMesh>(e);
    skin.bone_matrices.resize(2048);
    truth.begin_modify_component(world, e, "SkinnedMesh", nullptr, "Bones");
    skin.prev_bone_matrices.resize(2048);
    truth.end_modify(world, e);
    CHECK_GE(truth.retained_memory_bytes(), 6144u * sizeof(Matrix4x4));
    truth.set_max_history_bytes(2048u * sizeof(Matrix4x4));
    CHECK_FALSE(truth.can_undo());
    CHECK_EQ(truth.retained_memory_bytes(), 0u);
}

TEST_CASE("editor::undo::seeded_mixed_edits_restore_order_identity_and_values")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));
    auto& ctx   = harness.context();
    auto& world = harness.world();
    auto& truth = harness.editor().session.truth;
    auto  root  = harness.scene_manager().get_active()->root;
    auto  group = world.create("Randomized");
    world.add_child(root, SceneNode(group));
    for (int i = 0; i < 6; ++i)
        world.add_child(SceneNode(group), SceneNode(world.create("Seed")));
    truth.reset();
    truth.set_max_history(512);
    auto state = [&] {
        String result;
        auto   visit = [&](auto& self, Entity e) -> void {
            result += "(" + std::to_string(truth.id_of(e)) + ":" + world.get_component<NodeName>(e).name + ":" + std::to_string(world.get_component<TransformLocal>(e).position.x);
            if (auto kids = world.registry.try_get<Children>(e)) {
                for (auto child : kids->nodes) {
                    REQUIRE(world.registry.valid(child.entity));
                    REQUIRE_EQ(world.get_component<Parent>(child).node.entity, e);
                    self(self, child.entity);
                }
            }
            result += ")";
        };
        visit(visit, group);
        return result;
    };
    for (uint seed : {123u, 815u, 1999u}) {
        CAPTURE(seed);
        std::mt19937 random(seed);
        auto         initial        = state();
        const auto   original_count = world.registry.view<NodeName>().size();
        for (int step = 0; step < 96; ++step) {
            auto  kids = world.registry.try_get<Children>(group);
            usize n    = kids ? kids->nodes.size() : 0;
            if (!n) {
                create_empty_entity(ctx, SceneNode(group));
                continue;
            }
            Entity target = kids->nodes[random() % n].entity;
            select_entities(ctx, View<Entity>(&target, 1));
            switch (random() % 5) {
                case 0:
                    create_empty_entity(ctx, SceneNode(group));
                    break;
                case 1:
                    delete_entity_action(ctx, target);
                    break;
                case 2:
                    if (n < 18) duplicate_entity_action(ctx, target);
                    break;
                case 3:
                {
                    Entity parent = kids->nodes[random() % n].entity;
                    if (parent != target) reparent_entities_action(ctx, View<Entity>(&target, 1), SceneNode(parent));
                    break;
                }
                default:
                    truth.begin_modify_component(world, target, "TransformLocal", nullptr, "Move");
                    world.get_component<TransformLocal>(target).position.x += 1.f;
                    truth.end_modify(world, target);
                    break;
            }
        }
        auto final_state = state();
        while (truth.can_undo())
            REQUIRE(truth.undo(ctx));
        REQUIRE_EQ(state(), initial);
        REQUIRE_EQ(world.registry.view<NodeName>().size(), original_count);
        while (truth.can_redo())
            REQUIRE(truth.redo(ctx));
        REQUIRE_EQ(state(), final_state);
        while (truth.can_undo())
            REQUIRE(truth.undo(ctx));
        REQUIRE_EQ(state(), initial);
        REQUIRE_EQ(world.registry.view<NodeName>().size(), original_count);
        truth.reset();
    }
}
