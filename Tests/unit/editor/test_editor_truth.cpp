#include <doctest/doctest.h>

#include <Lyra/Scene.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "Common/EditorTruth.h"

using namespace lyra;

template <typename T>
static ComponentDescriptor make_test_descriptor(CString name)
{
    return ComponentDescriptor{
        .name          = name,
        .category      = "Test",
        .icon          = "",
        .has_component = [](const World& world, SceneNode node) -> bool {
            return world.any_of<T>(node);
        },
        .inspect  = nullptr,
        .snapshot = [](const World& world, SceneNode node) -> ComponentData {
            if (world.any_of<T>(node)) {
                return make_ref<T>(world.get_component<T>(node));
            }
            return nullptr;
        },
        .restore = [](World& world, SceneNode node, ComponentData state) {
            if (state) {
                world.add_component<T>(node, *static_cast<const T*>(state.get()));
            }
        },
    };
}

TEST_CASE("editor::truth_create_delete_resurrect_identity")
{
    World       world;
    EditorTruth truth;

    Entity  node = world.create("Hero");
    TruthID id   = truth.id_of(node);
    CHECK_NE(id, INVALID_TRUTH_ID);
    CHECK((truth.entity_of(id) == node));

    // step 1: move Hero from (0, 0, 0) to (5, 2, -3)
    truth.begin_modify(world, node, "Move Hero");
    world.get_component<TransformLocal>(node).position = Vector3(5.0f, 2.0f, -3.0f);
    truth.end_modify(world, node);

    // step 2: delete Hero
    truth.destroy_subtree_recorded(world, node, "Delete Hero");
    CHECK_FALSE(world.registry.valid(node));
    CHECK((truth.entity_of(id) == entt::null));
    CHECK_EQ(truth.undo_count(), 2);
    CHECK_EQ(truth.undo_label(), "Delete Hero");

    // undo step 2: Hero is resurrected under the SAME TruthID even if Entity handle changed
    REQUIRE(truth.undo(world));
    Entity resurrected = truth.entity_of(id);
    REQUIRE((resurrected != entt::null));
    REQUIRE(world.registry.valid(resurrected));
    CHECK_EQ(truth.find_id(resurrected), id);
    CHECK_EQ(world.get_component<NodeName>(resurrected).name, "Hero");
    CHECK_EQ(world.get_component<TransformLocal>(resurrected).position, Vector3(5.0f, 2.0f, -3.0f));

    // undo step 1: earlier Move transaction STILL resolves through stable TruthID
    REQUIRE(truth.undo(world));
    CHECK_EQ(world.get_component<TransformLocal>(resurrected).position, Vector3(0.0f, 0.0f, 0.0f));
    CHECK_FALSE(truth.can_undo());
    CHECK_EQ(truth.redo_count(), 2);

    // redo both steps
    REQUIRE(truth.redo(world));
    CHECK_EQ(world.get_component<TransformLocal>(resurrected).position, Vector3(5.0f, 2.0f, -3.0f));
    REQUIRE(truth.redo(world));
    CHECK_FALSE(world.registry.valid(resurrected));
    CHECK((truth.entity_of(id) == entt::null));
    CHECK_FALSE(truth.can_redo());
}

TEST_CASE("editor::truth_subtree_order_and_sibling_index")
{
    World       world;
    EditorTruth truth;

    Entity root = world.create("Root");
    Entity a    = world.create("A");
    Entity b    = world.create("B");
    Entity c    = world.create("C");
    Entity b1   = world.create("B1");

    world.add_child(root, a);
    world.add_child(root, b);
    world.add_child(root, c);
    world.add_child(b, b1);
    world.get_component<TransformLocal>(b1).position = Vector3(1.0f, 2.0f, 3.0f);

    TruthID b_id  = truth.id_of(b);
    TruthID b1_id = truth.id_of(b1);

    // delete middle child subtree B (and grandchild B1)
    truth.destroy_subtree_recorded(world, b, "Delete B");
    CHECK_FALSE(world.registry.valid(b));
    CHECK_FALSE(world.registry.valid(b1));
    REQUIRE_EQ(world.get_component<Children>(root).nodes.size(), 2);
    CHECK_EQ(world.get_component<NodeName>(world.get_component<Children>(root).nodes[0]).name, "A");
    CHECK_EQ(world.get_component<NodeName>(world.get_component<Children>(root).nodes[1]).name, "C");

    // undo restores B at exact sibling index 1, along with grandchild B1
    REQUIRE(truth.undo(world));
    const auto& children = world.get_component<Children>(root).nodes;
    REQUIRE_EQ(children.size(), 3);
    CHECK_EQ(world.get_component<NodeName>(children[0]).name, "A");
    CHECK_EQ(world.get_component<NodeName>(children[1]).name, "B");
    CHECK_EQ(world.get_component<NodeName>(children[2]).name, "C");

    Entity b_restored  = truth.entity_of(b_id);
    Entity b1_restored = truth.entity_of(b1_id);
    REQUIRE((b_restored != entt::null));
    REQUIRE((b1_restored != entt::null));
    CHECK((children[1].entity == b_restored));
    REQUIRE(world.any_of<Children>(b_restored));
    REQUIRE_EQ(world.get_component<Children>(b_restored).nodes.size(), 1);
    CHECK((world.get_component<Children>(b_restored).nodes[0].entity == b1_restored));
    CHECK_EQ(world.get_component<TransformLocal>(b1_restored).position, Vector3(1.0f, 2.0f, 3.0f));

    // redo destroys B and B1 cleanly again
    REQUIRE(truth.redo(world));
    CHECK_FALSE(world.registry.valid(b_restored));
    CHECK_FALSE(world.registry.valid(b1_restored));
    CHECK_EQ(world.get_component<Children>(root).nodes.size(), 2);
}

TEST_CASE("editor::truth_reflected_components_and_non_pod")
{
    World       world;
    ScriptLayer scripting;
    scripting.register_component(make_test_descriptor<TransformLocal>("TransformLocal"));
    scripting.register_component(make_test_descriptor<PointLight>("PointLight"));
    scripting.register_component(make_test_descriptor<SkinnedMesh>("SkinnedMesh"));

    EditorTruth truth;

    Entity e = world.create("Character");
    world.add_component<PointLight>(e, PointLight{.color = Vector3(1.0f, 0.5f, 0.25f), .intensity = 250.0f});

    SkinnedMesh skinned;
    skinned.bone_matrices.push_back(Matrix4x4(2.0f));
    skinned.bone_matrices.push_back(Matrix4x4(3.0f));
    world.add_component<SkinnedMesh>(e, skinned);

    TruthID id = truth.id_of(e);

    // modify both PointLight and non-POD SkinnedMesh
    truth.begin_modify(world, e, "Edit Character", &scripting);
    world.get_component<PointLight>(e).intensity = 900.0f;
    world.get_component<SkinnedMesh>(e).bone_matrices.push_back(Matrix4x4(4.0f));
    truth.end_modify(world, e, &scripting);

    // delete and undo delete to test full component resurrection
    truth.destroy_subtree_recorded(world, e, "Delete Character", &scripting);
    CHECK_FALSE(world.registry.valid(e));

    REQUIRE(truth.undo(world, nullptr, &scripting));
    Entity resurrected = truth.entity_of(id);
    REQUIRE(world.registry.valid(resurrected));
    REQUIRE(world.any_of<PointLight>(resurrected));
    REQUIRE(world.any_of<SkinnedMesh>(resurrected));
    CHECK_EQ(world.get_component<PointLight>(resurrected).intensity, doctest::Approx(900.0f));
    CHECK_EQ(world.get_component<SkinnedMesh>(resurrected).bone_matrices.size(), 3);

    // undo modify restores pre-edit intensity and bone_matrices vector
    REQUIRE(truth.undo(world, nullptr, &scripting));
    CHECK_EQ(world.get_component<PointLight>(resurrected).intensity, doctest::Approx(250.0f));
    CHECK_EQ(world.get_component<SkinnedMesh>(resurrected).bone_matrices.size(), 2);
    CHECK_EQ(world.get_component<SkinnedMesh>(resurrected).bone_matrices[1][0][0], doctest::Approx(3.0f));
}

TEST_CASE("editor::truth_branching_saved_cursor_and_max_history")
{
    World       world;
    EditorTruth truth(3);

    Entity e = world.create("Box");
    CHECK(truth.is_at_saved_state());

    // edit 1 & edit 2
    truth.begin_modify(world, e, "Move 1");
    world.get_component<TransformLocal>(e).position.x = 1.0f;
    truth.end_modify(world, e);
    CHECK_FALSE(truth.is_at_saved_state());

    truth.begin_modify(world, e, "Move 2");
    world.get_component<TransformLocal>(e).position.x = 2.0f;
    truth.end_modify(world, e);

    // mark saved at cursor == 2
    truth.mark_saved();
    CHECK(truth.is_at_saved_state());

    // undo -> dirty, redo -> clean
    REQUIRE(truth.undo(world));
    CHECK_FALSE(truth.is_at_saved_state());
    REQUIRE(truth.redo(world));
    CHECK(truth.is_at_saved_state());

    // undo -> branch with new edit: old saved point on redo branch is invalidated
    REQUIRE(truth.undo(world));
    truth.begin_modify(world, e, "Move 3");
    world.get_component<TransformLocal>(e).position.x = 3.0f;
    truth.end_modify(world, e);
    CHECK_FALSE(truth.can_redo());
    CHECK_FALSE(truth.is_at_saved_state());
    REQUIRE(truth.undo(world));
    CHECK_FALSE(truth.is_at_saved_state());
    REQUIRE(truth.redo(world));

    // exceed max_history == 3
    truth.begin_modify(world, e, "Move 4");
    world.get_component<TransformLocal>(e).position.x = 4.0f;
    truth.end_modify(world, e);

    truth.begin_modify(world, e, "Move 5");
    world.get_component<TransformLocal>(e).position.x = 5.0f;
    truth.end_modify(world, e);

    CHECK_EQ(truth.history_size(), 3);
    CHECK_EQ(truth.undo_count(), 3);
    CHECK_EQ(truth.undo_label(), "Move 5");
}

TEST_CASE("editor::truth_destroy_children_and_reparent")
{
    World       world;
    EditorTruth truth;

    Entity root = world.create("Root");
    Entity c1   = world.create("C1");
    Entity c2   = world.create("C2");
    world.add_child(root, c1);
    world.add_child(root, c2);

    // reparent c2 under c1
    truth.begin_modify(world, c2, "Reparent C2");
    world.reparent(c2, c1);
    truth.end_modify(world, c2);

    CHECK((world.get_component<Parent>(c2).node.entity == c1));
    CHECK_EQ(world.get_component<Children>(root).nodes.size(), 1);

    // undo reparent puts c2 back under root at index 1
    REQUIRE(truth.undo(world));
    CHECK((world.get_component<Parent>(c2).node.entity == root));
    REQUIRE_EQ(world.get_component<Children>(root).nodes.size(), 2);
    CHECK((world.get_component<Children>(root).nodes[1].entity == c2));

    // destroy all children of root in one transaction
    truth.destroy_children_recorded(world, root, "Clear Children");
    CHECK_FALSE(world.any_of<Children>(root));
    CHECK_FALSE(world.registry.valid(c1));
    CHECK_FALSE(world.registry.valid(c2));

    // undo restores both children in original order
    REQUIRE(truth.undo(world));
    REQUIRE(world.any_of<Children>(root));
    REQUIRE_EQ(world.get_component<Children>(root).nodes.size(), 2);
    CHECK_EQ(world.get_component<NodeName>(world.get_component<Children>(root).nodes[0]).name, "C1");
    CHECK_EQ(world.get_component<NodeName>(world.get_component<Children>(root).nodes[1]).name, "C2");
}

TEST_CASE("editor::truth_scoped_and_nested_transactions")
{
    World       world;
    EditorTruth truth;

    Entity a = world.create("Alpha");
    Entity b = world.create("Beta");

    // null-pointer guard is a safe no-op
    {
        ScopedTransaction null_tx(static_cast<EditorTruth*>(nullptr), "Noop");
    }

    // empty transaction does not push onto history
    {
        ScopedTransaction empty_tx(truth, "Empty");
        CHECK(truth.is_in_transaction());
    }
    CHECK_FALSE(truth.is_in_transaction());
    CHECK_EQ(truth.history_size(), 0);

    // group create + multiple modifies + nested transaction into one atomic undo step
    TruthID spawned_id = INVALID_TRUTH_ID;
    {
        ScopedTransaction outer(truth, "Batch Arrange");

        truth.begin_modify(world, a, "Move Alpha");
        world.get_component<TransformLocal>(a).position = Vector3(1.0f, 0.0f, 0.0f);
        truth.end_modify(world, a);

        {
            ScopedTransaction inner(truth, "Inner Rename");
            truth.begin_modify(world, a, "Rename Alpha");
            world.set_name(a, "AlphaPrime");
            truth.end_modify(world, a);

            truth.begin_modify(world, b, "Move Beta");
            world.get_component<TransformLocal>(b).position = Vector3(2.0f, 0.0f, 0.0f);
            truth.end_modify(world, b);
        }

        Entity spawned = world.create("Gamma");
        truth.record_create_subtree(world, spawned, "Create Gamma");
        spawned_id = truth.find_id(spawned);

        // nothing committed until outer scope exits
        CHECK_EQ(truth.history_size(), 0);
    }

    CHECK_FALSE(truth.is_in_transaction());
    REQUIRE_EQ(truth.undo_count(), 1);
    CHECK_EQ(truth.undo_label(), "Batch Arrange");

    // single undo reverts create, rename, and both moves
    REQUIRE(truth.undo(world));
    CHECK_EQ(world.get_component<NodeName>(a).name, "Alpha");
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(0.0f, 0.0f, 0.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(0.0f, 0.0f, 0.0f));
    CHECK((truth.entity_of(spawned_id) == entt::null));
    CHECK_FALSE(truth.can_undo());

    // single redo re-applies all grouped operations
    REQUIRE(truth.redo(world));
    CHECK_EQ(world.get_component<NodeName>(a).name, "AlphaPrime");
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(1.0f, 0.0f, 0.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(2.0f, 0.0f, 0.0f));
    Entity gamma_redone = truth.entity_of(spawned_id);
    REQUIRE((gamma_redone != entt::null));
    CHECK(world.registry.valid(gamma_redone));
    CHECK_EQ(world.get_component<NodeName>(gamma_redone).name, "Gamma");
}
