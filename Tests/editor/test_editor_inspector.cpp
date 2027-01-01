#include <chrono>
#include <fstream>

#include <doctest/doctest.h>

#include <Lyra/Assets.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Scripting.hpp>
#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"
#include "Common/EditorAssetSlot.h"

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

struct OneShotInspectEnv
{
    World*                     world   = nullptr;
    Entity                     entity  = entt::null;
    const ComponentDescriptor* desc    = nullptr;
    bool                       fired   = false;
    bool                       changed = false;
    ComponentData              before;
};

static OneShotInspectEnv g_one_shot_inspect_env{};

static void run_one_shot_mesh_inspect(AppContext&)
{
    if (!g_one_shot_inspect_env.fired && g_one_shot_inspect_env.world && g_one_shot_inspect_env.desc) {
        InspectHooks hooks{
            .before_change = [](void* user) {
                auto st    = static_cast<OneShotInspectEnv*>(user);
                st->before = st->desc->snapshot(*st->world, SceneNode(st->entity));
            },
            .user           = &g_one_shot_inspect_env,
            .edit_reference = [](void* user, CString, GUID& guid, UUID, CString) -> bool {
                auto st = static_cast<OneShotInspectEnv*>(user);
                if (!st->fired) {
                    st->fired = true;
                    guid      = 0xABCD0001ULL;
                    return true;
                }
                return false;
            },
        };
        bool open = true;
        ui::panel("NotificationTestHost", &open, [&]() {
            g_one_shot_inspect_env.changed = g_one_shot_inspect_env.desc->inspect_fields(
                *g_one_shot_inspect_env.world,
                SceneNode(g_one_shot_inspect_env.entity),
                &hooks);
        });
    }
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
    auto& truth     = harness.editor().session.truth;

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

TEST_CASE("editor::inspector::asset_slot_picker_type_filter_locate_and_undo")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& world     = harness.world();
    auto& inspector = harness.editor().inspector;
    auto& browser   = harness.editor().files;
    auto& ams       = harness.asset_server();

    // create a standalone material file in the temp project Assets folder
    Path          mat_os_path = harness.project().get_assets_root() / "custom_slot.material";
    MaterialAsset sample_mat{};
    sample_mat.shader_id        = "lyra:Standard";
    sample_mat.roughness_factor = 0.42f;
    REQUIRE(ams.save_asset(sample_mat, mat_os_path.string().c_str()).has_value());

    constexpr AssetID mat_guid = 0xAA00000000000011ULL;
    constexpr AssetID tex_guid = 0xBB00000000000022ULL;
    ams.register_asset_entry(mat_guid, Path("app://custom_slot.material"), MaterialAsset::type);
    ams.register_asset_entry(tex_guid, Path("app://dummy_albedo.png"), TextureAsset::type);

    // 1. AssetServer::list_assets filters strictly by AssetTypeID
    auto listed_mats = ams.list_assets(MaterialAsset::type);
    bool found_mat   = false;
    for (const auto& entry : listed_mats) {
        CHECK_EQ(entry.type, MaterialAsset::type);
        if (entry.guid == mat_guid) {
            found_mat = true;
        }
    }
    CHECK(found_mat);

    // 2. collect_compatible_assets includes procedural meshes for MeshAsset and rejects mismatched types
    auto mesh_entries  = collect_compatible_assets(ctx, MeshAsset::type);
    bool has_proc_cube = false;
    for (const auto& e : mesh_entries) {
        if (e.guid == PROCEDURAL_CUBE_GUID) {
            has_proc_cube = true;
        }
        CHECK_NE(e.guid, mat_guid);
        CHECK_NE(e.guid, tex_guid);
    }
    CHECK(has_proc_cube);

    // 3. resolve_asset_guid_for_type accepts matching extension/type and rejects mismatched type
    auto resolved_mat = resolve_asset_guid_for_type(ctx, "app://custom_slot.material", MaterialAsset::type);
    REQUIRE(resolved_mat.has_value());
    CHECK_EQ(*resolved_mat, mat_guid);
    CHECK_FALSE(resolve_asset_guid_for_type(ctx, "app://custom_slot.material", TextureAsset::type).has_value());

    // 4. BindGen InspectHooks routes Mesh::material through EditorAssetSlot with Undo support
    Entity cube = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE);
    REQUIRE((cube != entt::null));
    REQUIRE(harness.step(2));

    AssetID orig_mat_guid = world.get_component<Mesh>(cube).material.guid;
    String  slot_key      = "ent:" + std::to_string(static_cast<uint>(cube)) + ":Mesh:Material";
    harness.scene_manager().set_dirty(false);

    inspector.get_asset_picker().open_for_slot(slot_key, "Material", orig_mat_guid, MaterialAsset::type, "Material");
    inspector.get_asset_picker().submit_result(mat_guid);
    REQUIRE(harness.step(2));

    CHECK_EQ(world.get_component<Mesh>(cube).material.guid, mat_guid);
    CHECK(harness.scene_manager().is_dirty());

    CHECK(ui::command::execute("edit.undo"));
    REQUIRE(harness.step(1));
    CHECK_EQ(world.get_component<Mesh>(cube).material.guid, orig_mat_guid);

    // 5. AssetBrowserView::locate_asset selects the file cleanly
    CHECK(browser.locate_asset("app://custom_slot.material"));
    auto selected_path = browser.get_selected_asset_path();
    REQUIRE(selected_path.has_value());
    CHECK_EQ(selected_path->filename().string(), "custom_slot.material");
}

TEST_CASE("editor::inspector::live_material_asset_inspector_and_render_world")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& inspector = harness.editor().inspector;
    auto& browser   = harness.editor().files;
    auto& ams       = harness.asset_server();

    Path          mat_path = harness.project().get_assets_root() / "hero.material";
    MaterialAsset initial_mat{};
    initial_mat.shader_id         = "lyra:Standard";
    initial_mat.base_color_factor = Vector4(0.5f, 0.5f, 0.5f, 1.0f);
    initial_mat.roughness_factor  = 0.8f;
    REQUIRE(ams.save_asset(initial_mat, mat_path.string().c_str()).has_value());

    constexpr AssetID mat_guid = 0xCC00000000000033ULL;
    ams.register_asset_entry(mat_guid, Path("app://hero.material"), MaterialAsset::type);

    // selecting the material file in AssetBrowserView switches InspectorView into Material Asset mode
    REQUIRE(browser.select_asset_file(mat_path));
    REQUIRE(harness.step(2));
    REQUIRE(inspector.is_inspecting_asset());
    CHECK_EQ(inspector.get_inspected_asset_kind(), InspectedAssetKind::MATERIAL);
    REQUIRE(inspector.get_inspected_material() != nullptr);
    CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.8f));

    // live-edit parameters & texture slot (syncs to RenderWorld::set_material_param / set_material_texture)
    CHECK(inspector.set_inspected_material_param(ctx, "roughness", 0.25f));
    CHECK(inspector.set_inspected_material_param(ctx, "base_color", Vector4(0.9f, 0.2f, 0.1f, 1.0f)));
    CHECK(inspector.set_inspected_material_texture(ctx, "albedo_map", TextureAssetHandle(0x123456ULL)));
    CHECK(inspector.is_inspected_asset_dirty());
    REQUIRE(harness.step(2));

    // save & revert round-trip verifies disk persistence
    REQUIRE(inspector.save_inspected_asset(ctx));
    CHECK_FALSE(inspector.is_inspected_asset_dirty());

    CHECK(inspector.set_inspected_material_param(ctx, "roughness", 0.99f));
    CHECK(inspector.is_inspected_asset_dirty());
    REQUIRE(inspector.revert_inspected_asset(ctx));
    CHECK_FALSE(inspector.is_inspected_asset_dirty());
    REQUIRE(inspector.get_inspected_material() != nullptr);
    CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.25f));
    CHECK_EQ(inspector.get_inspected_material()->base_color_factor.x, doctest::Approx(0.9f));
    CHECK_EQ(inspector.get_inspected_material()->albedo_map.guid, 0x123456ULL);

    // selecting an entity in Hierarchy switches InspectorView back to Entity mode
    Entity cube = create_primitive_entity(ctx, PrimitiveMeshKind::CUBE);
    REQUIRE((cube != entt::null));
    REQUIRE(harness.step(2));
    CHECK_FALSE(inspector.is_inspecting_asset());
}

TEST_CASE("editor::inspector::matshader_pipeline_and_import_asset_inspectors")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& inspector = harness.editor().inspector;
    Path  assets    = harness.project().get_assets_root();

    // 1. .matshader inspection + save
    Path matshader_path = assets / "custom.matshader";
    {
        std::ofstream f(matshader_path);
        f << "#usda 1.0\n(\n    defaultPrim = \"CustomTest\"\n)\n"
             "def MaterialShader \"CustomTest\"\n{\n"
             "    uniform token  info:id           = \"game:CustomTest\"\n"
             "    uniform string lyra:shaderModule = \"sys://Shaders/Shading/Standard.slang\"\n"
             "    uniform string lyra:shaderType   = \"StandardMaterial\"\n"
             "    uniform string lyra:domain       = \"surface\"\n"
             "    uniform string lyra:blendMode    = \"opaque\"\n"
             "    uniform string lyra:cullMode     = \"back\"\n"
             "    uniform bool   lyra:depthWrite   = true\n"
             "    uniform bool   lyra:depthTest    = true\n"
             "}\n";
    }
    REQUIRE(inspector.inspect_asset(ctx, matshader_path, "app://custom.matshader"));
    CHECK_EQ(inspector.get_inspected_asset_kind(), InspectedAssetKind::MATERIAL_SHADER);
    REQUIRE(inspector.get_inspected_matshader() != nullptr);
    CHECK_EQ(inspector.get_inspected_matshader()->shader_id, "game:CustomTest");
    REQUIRE(harness.step(2));
    CHECK(inspector.save_inspected_asset(ctx));

    // 2. .pipeline inspection + save round-trip
    Path          pipeline_path = assets / "custom.pipeline";
    PipelineAsset sample_pipe{};
    sample_pipe.pipeline_type         = PipelineType::RENDER;
    sample_pipe.shader.module         = "sys://Shaders/Forward.slang";
    sample_pipe.shader.vertex_entry   = "vsmain";
    sample_pipe.shader.fragment_entry = "fsmain";
    {
        std::ofstream f(pipeline_path);
        f << sample_pipe.serialize_toml();
    }
    REQUIRE(inspector.inspect_asset(ctx, pipeline_path, "app://custom.pipeline"));
    CHECK_EQ(inspector.get_inspected_asset_kind(), InspectedAssetKind::PIPELINE);
    REQUIRE(inspector.get_inspected_pipeline() != nullptr);
    CHECK_EQ(inspector.get_inspected_pipeline()->shader.module, "sys://Shaders/Forward.slang");
    REQUIRE(harness.step(2));
    CHECK(inspector.save_inspected_asset(ctx));

    // 3. .import metadata inspection + save
    Path import_path = assets / "albedo.png.import";
    {
        std::ofstream f(import_path);
        f << "{\"guid\": 12345, \"type\": \"TextureAsset\", \"srgb\": true, \"mipmaps\": true}\n";
    }
    REQUIRE(inspector.inspect_asset(ctx, import_path, "app://albedo.png.import"));
    CHECK_EQ(inspector.get_inspected_asset_kind(), InspectedAssetKind::IMPORT_META);
    REQUIRE(harness.step(2));
    CHECK(inspector.save_inspected_asset(ctx));
}

TEST_CASE("editor::inspector::lock_pin_and_multi_entity_batch_editing")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& world     = harness.world();
    auto& inspector = harness.editor().inspector;
    auto& browser   = harness.editor().files;
    auto& selection = harness.selection();
    auto  scripting = ctx.services.try_get<ScriptLayer*>();
    REQUIRE(scripting != nullptr);

    Entity a = create_point_light_entity(ctx);
    Entity b = create_point_light_entity(ctx);
    REQUIRE((a != entt::null));
    REQUIRE((b != entt::null));

    world.get_component<TransformLocal>(a).position = Vector3(1.0f, 2.0f, 3.0f);
    world.get_component<TransformLocal>(b).position = Vector3(4.0f, 5.0f, 6.0f);
    CHECK(inspector.add_component(ctx, SceneNode(a), "RigidBodyComponent"));
    REQUIRE(harness.step(2));

    // 1. Inspector Lock pins entity target across entity & asset selection changes
    selection.select_only(a);
    REQUIRE(harness.step(1));
    inspector.set_locked(ctx, true);
    CHECK(inspector.is_locked());

    selection.select_only(b);
    Path mat_path = harness.project().get_assets_root() / "pin_test.material";
    {
        MaterialAsset mat{};
        REQUIRE(harness.asset_server().save_asset(mat, mat_path.string().c_str()).has_value());
    }
    REQUIRE(browser.select_asset_file(mat_path));
    REQUIRE(harness.step(2));

    auto pinned = inspector.get_inspected_entities(ctx);
    REQUIRE_EQ(pinned.size(), 1);
    CHECK_EQ(pinned[0], a);
    CHECK_FALSE(inspector.is_inspecting_asset());

    // unlocking returns to live entity selection
    inspector.set_locked(ctx, false);
    CHECK_FALSE(inspector.is_locked());
    REQUIRE(harness.step(1));
    auto live = inspector.get_inspected_entities(ctx);
    REQUIRE_EQ(live.size(), 1);
    CHECK_EQ(live[0], b);

    // locking in Asset mode keeps asset inspector active when selecting entities
    REQUIRE(inspector.inspect_asset(ctx, mat_path, "app://pin_test.material"));
    inspector.set_locked(ctx, true);
    selection.select_only(a);
    REQUIRE(harness.step(2));
    CHECK(inspector.is_inspecting_asset());
    inspector.set_locked(ctx, false);
    REQUIRE(harness.step(1));
    CHECK_FALSE(inspector.is_inspecting_asset());

    // 2. Multi-entity common component intersection & single-transaction batch edits
    Entity targets[] = {a, b};
    selection.select_many(targets);
    REQUIRE(harness.step(2));

    auto common = inspector.collect_common_components(world, *scripting, targets);
    bool has_pl = false;
    bool has_rb = false;
    for (auto desc : common) {
        if (StringView(desc->name) == "PointLight") has_pl = true;
        if (StringView(desc->name) == "RigidBodyComponent") has_rb = true;
    }
    CHECK(has_pl);
    CHECK_FALSE(has_rb);

    // axis-masked batch position edit updates ONLY X on both entities in 1 undoable transaction
    harness.scene_manager().set_dirty(false);
    auto& batch_history = harness.editor().session.truth;
    batch_history.reset_metrics();
    const auto count_before_drag = batch_history.undo_count();
    CHECK(inspector.batch_set_position(ctx, targets, Vector3(7.0f), 1, true));
    CHECK(inspector.batch_set_position(ctx, targets, Vector3(8.0f), 1, true));
    CHECK_EQ(batch_history.undo_count(), count_before_drag);
    CHECK(inspector.batch_set_position(ctx, targets, Vector3(10.0f, 99.0f, 99.0f), 1u << 0));
    CHECK_EQ(batch_history.undo_count(), count_before_drag + 1);
    CHECK_EQ(batch_history.capture_entity_count(), 0u);
    world.get_component<PointLight>(a).intensity = 987.f;
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(10.0f, 2.0f, 3.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(10.0f, 5.0f, 6.0f));
    CHECK(harness.scene_manager().is_dirty());

    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(1.0f, 2.0f, 3.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(4.0f, 5.0f, 6.0f));

    CHECK_EQ(world.get_component<PointLight>(a).intensity, 987.f);

    // batch disable PointLight on both in 1 undo step
    CHECK(inspector.batch_set_component_disabled(ctx, targets, "PointLight", true));
    CHECK(world.any_of<Disabled<PointLight>>(a));
    CHECK(world.any_of<Disabled<PointLight>>(b));
    CHECK(ui::command::execute("edit.undo"));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(a));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(b));

    CHECK_EQ(batch_history.capture_entity_count(), 0u);
    // batch add & remove AudioSourceComponent in 1 undo step each
    CHECK(inspector.batch_add_component(ctx, targets, "AudioSourceComponent"));
    CHECK(world.any_of<AudioSourceComponent>(a));
    CHECK(world.any_of<AudioSourceComponent>(b));
    CHECK(inspector.batch_remove_component(ctx, targets, "AudioSourceComponent"));
    CHECK_FALSE(world.any_of<AudioSourceComponent>(a));
    CHECK_FALSE(world.any_of<AudioSourceComponent>(b));
    CHECK(ui::command::execute("edit.undo"));
    CHECK(world.any_of<AudioSourceComponent>(a));
    CHECK(world.any_of<AudioSourceComponent>(b));
    CHECK(ui::command::execute("edit.undo"));
    CHECK_FALSE(world.any_of<AudioSourceComponent>(a));
    CHECK_FALSE(world.any_of<AudioSourceComponent>(b));

    // batch scale (Y axis only) & batch rotation (Y axis only) + single-step undo
    world.get_component<TransformLocal>(a).scale = Vector3(1.0f, 1.0f, 1.0f);
    world.get_component<TransformLocal>(b).scale = Vector3(2.0f, 1.0f, 3.0f);
    CHECK(inspector.batch_set_scale(ctx, targets, Vector3(9.0f, 5.0f, 9.0f), 1u << 1));
    CHECK_EQ(world.get_component<TransformLocal>(a).scale, Vector3(1.0f, 5.0f, 1.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).scale, Vector3(2.0f, 5.0f, 3.0f));
    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<TransformLocal>(a).scale, Vector3(1.0f, 1.0f, 1.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).scale, Vector3(2.0f, 1.0f, 3.0f));

    CHECK(inspector.batch_set_rotation_euler(ctx, targets, Vector3(0.0f, 45.0f, 0.0f), 1u << 1));
    CHECK_EQ(glm::degrees(glm::eulerAngles(world.get_component<TransformLocal>(a).rotation)).y, doctest::Approx(45.0f).epsilon(0.1f));
    CHECK_EQ(glm::degrees(glm::eulerAngles(world.get_component<TransformLocal>(b).rotation)).y, doctest::Approx(45.0f).epsilon(0.1f));
    CHECK(ui::command::execute("edit.undo"));

    // batch reset PointLight on both in 1 undo step
    world.get_component<PointLight>(a).intensity = 444.0f;
    world.get_component<PointLight>(b).intensity = 888.0f;
    CHECK(inspector.batch_reset_component(ctx, targets, "PointLight"));
    CHECK_EQ(world.get_component<PointLight>(a).intensity, doctest::Approx(PointLight{}.intensity));
    CHECK_EQ(world.get_component<PointLight>(b).intensity, doctest::Approx(PointLight{}.intensity));
    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<PointLight>(a).intensity, doctest::Approx(444.0f));
    CHECK_EQ(world.get_component<PointLight>(b).intensity, doctest::Approx(888.0f));
    REQUIRE(harness.step(1));
}

TEST_CASE("editor::environment::settings_panel_persistence_and_backend")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx = harness.context();
    auto& env = harness.editor().environment;
    CHECK(harness.editor().panel_visibility.show_environment);
    CHECK_EQ(ctx.services.try_get<EnvironmentView*>(), &env);

    // untitled scene resolves to <project_root>/Renderer.toml
    Path default_cfg = env.resolve_settings_path(ctx);
    CHECK_EQ(default_cfg.filename().string(), "Renderer.toml");

    // saving active scene resolves sidecar <scene_stem>.render.toml
    REQUIRE(harness.scene_manager().save(Path("app://EnvTest.scene")).has_value());
    Path sidecar_cfg = env.resolve_settings_path(ctx);
    CHECK_EQ(sidecar_cfg.filename().string(), "EnvTest.render.toml");

    // save & load round-trip on active renderer
    CHECK(env.save_settings(ctx));
    CHECK(fs::exists(sidecar_cfg));
    CHECK(env.load_settings(ctx));

    // backend switch to active Forward backend succeeds cleanly
    CHECK(env.switch_renderer_backend(ctx, RendererBackend::FORWARD));
    REQUIRE(harness.step(2));
}

TEST_CASE("editor::inspector::dirty_asset_preserved_across_selection_and_close_guard")
{
    {
        EditorTestHarness harness;
        REQUIRE(harness.step(3));

        auto& ctx       = harness.context();
        auto& inspector = harness.editor().inspector;
        auto& selection = harness.selection();
        auto& ams       = harness.asset_server();
        Path  assets    = harness.project().get_assets_root();

        Path          mat_path = assets / "unsaved_guard.material";
        MaterialAsset mat_disk{};
        mat_disk.shader_id        = "lyra:Standard";
        mat_disk.roughness_factor = 0.8f;
        REQUIRE(ams.save_asset(mat_disk, mat_path.string().c_str()).has_value());

        REQUIRE(inspector.inspect_asset(ctx, mat_path, "app://unsaved_guard.material"));
        REQUIRE(inspector.set_inspected_material_param(ctx, "roughness", 0.12f));
        CHECK(inspector.is_inspected_asset_dirty());
        CHECK(inspector.has_dirty_assets());
        CHECK_EQ(inspector.dirty_asset_count(), 1u);

        // 1. Selecting an entity switches inspector mode without discarding the dirty asset document (H5)
        Entity e = create_empty_entity(ctx);
        harness.scene_manager().set_dirty(false); // isolate asset dirty guard from scene dirty
        harness.dialogs().push_confirm(false);
        selection.select_only(e);
        REQUIRE(harness.step(1));
        CHECK(inspector.is_inspecting_asset());
        selection.clear();
        REQUIRE(harness.step(1));
        harness.dialogs().push_confirm(true);
        selection.select_only(e);
        REQUIRE(harness.step(2));
        CHECK_FALSE(inspector.is_inspecting_asset());
        CHECK(inspector.has_dirty_assets());
        CHECK_EQ(inspector.dirty_asset_count(), 1u);

        // 2. Window close with clean scene + dirty asset triggers unsaved-changes confirm dialog
        harness.dialogs().clear_recorded();
        harness.dialogs().push_confirm(false);
        harness.dialogs().push_confirm(false);
        mockwindow::request_close(harness.window_handle());
        REQUIRE_EQ(harness.dialogs().recorded.size(), 2);
        CHECK_EQ(harness.dialogs().recorded[0].kind, "confirm");
        CHECK(harness.step(1)); // close cancelled -> still running and edits still preserved
        CHECK(inspector.has_dirty_assets());

        // 3. Re-selecting the asset restores the unsaved roughness value (0.12) rather than wiping from disk (0.8)
        REQUIRE(inspector.inspect_asset(ctx, mat_path, "app://unsaved_guard.material"));
        REQUIRE(inspector.get_inspected_material() != nullptr);
        CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.12f));
        CHECK(inspector.is_inspected_asset_dirty());

        // 4. Reverting restores disk value (0.8) and clears dirty tracking
        REQUIRE(inspector.revert_inspected_asset(ctx));
        REQUIRE(inspector.get_inspected_material() != nullptr);
        CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.8f));
        CHECK_FALSE(inspector.has_dirty_assets());
        CHECK_EQ(inspector.dirty_asset_count(), 0u);

        // 5. Window close with dirty asset -> Save before closing persists edits and approves close
        REQUIRE(inspector.set_inspected_material_param(ctx, "roughness", 0.35f));
        CHECK(inspector.has_dirty_assets());
        harness.dialogs().clear_recorded();
        harness.dialogs().push_confirm(true); // Save before closing
        mockwindow::request_close(harness.window_handle());
        CHECK_FALSE(inspector.has_dirty_assets());
        {
            AssetDocumentManager verify_saved;
            REQUIRE(verify_saved.open(ctx, mat_path, "app://unsaved_guard.material"));
            CHECK_EQ(verify_saved.active().material.roughness_factor, doctest::Approx(0.35f));
        }
    }

    // 6. Window close with dirty asset -> Discard edits rolls back and approves close
    {
        EditorTestHarness discard_harness;
        REQUIRE(discard_harness.step(3));
        auto& dctx  = discard_harness.context();
        auto& dinsp = discard_harness.editor().inspector;
        Path  dmat  = discard_harness.project().get_assets_root() / "discard_close.material";
        {
            MaterialAsset m{};
            m.shader_id        = "lyra:Standard";
            m.roughness_factor = 0.6f;
            REQUIRE(discard_harness.asset_server().save_asset(m, dmat.string().c_str()).has_value());
        }
        discard_harness.scene_manager().set_dirty(false);
        REQUIRE(dinsp.inspect_asset(dctx, dmat, "app://discard_close.material"));
        REQUIRE(dinsp.set_inspected_material_param(dctx, "roughness", 0.11f));
        discard_harness.dialogs().push_confirm(false); // Do not save
        discard_harness.dialogs().push_confirm(true);  // Confirm discard
        mockwindow::request_close(discard_harness.window_handle());
        CHECK_FALSE(dinsp.has_dirty_assets());
        AssetDocumentManager verify_disk;
        REQUIRE(verify_disk.open(dctx, dmat, "app://discard_close.material"));
        CHECK_EQ(verify_disk.active().material.roughness_factor, doctest::Approx(0.6f));
    }
}

TEST_CASE("editor::inspector::field_level_multi_edit_and_render_invalidation")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto& inspector    = harness.editor().inspector;
    auto  scripting    = ctx.services.try_get<ScriptLayer*>();
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    REQUIRE(scripting != nullptr);
    REQUIRE(render_world != nullptr);

    // 1. C3 regression: Light A (intensity=10, color=Red) and Light B (intensity=20, color=Blue)
    Entity light_a = create_point_light_entity(ctx);
    Entity light_b = create_point_light_entity(ctx);
    REQUIRE((light_a != entt::null));
    REQUIRE((light_b != entt::null));

    world.get_component<PointLight>(light_a).intensity = 10.0f;
    world.get_component<PointLight>(light_a).color     = Vector3(1.0f, 0.0f, 0.0f);
    world.get_component<PointLight>(light_b).intensity = 20.0f;
    world.get_component<PointLight>(light_b).color     = Vector3(0.0f, 0.0f, 1.0f);

    const ComponentDescriptor* pl_desc = nullptr;
    for (const auto& c : scripting->get_components()) {
        if (c.name && StringView(c.name) == "PointLight") {
            pl_desc = &c;
            break;
        }
    }
    REQUIRE(pl_desc != nullptr);
    REQUIRE(pl_desc->fields_equal != nullptr);
    REQUIRE(pl_desc->copy_field != nullptr);
    REQUIRE(pl_desc->notify_modified != nullptr);

    auto intensity_idx = inspector.find_component_field_index(*pl_desc, "intensity");
    auto color_idx     = inspector.find_component_field_index(*pl_desc, "color");
    REQUIRE(intensity_idx.has_value());
    REQUIRE(color_idx.has_value());

    // Mixed-value detection per field
    CHECK_FALSE(pl_desc->fields_equal(world, SceneNode(light_a), SceneNode(light_b), *intensity_idx));
    CHECK_FALSE(pl_desc->fields_equal(world, SceneNode(light_a), SceneNode(light_b), *color_idx));

    // Edit ONLY intensity on light_a -> 30 and propagate ONLY intensity field to light_b
    world.get_component<PointLight>(light_a).intensity = 30.0f;
    Entity targets[]                                   = {light_a, light_b};
    uint   changed_fields[]                            = {*intensity_idx};
    REQUIRE(inspector.batch_copy_component_fields(ctx, targets, "PointLight", changed_fields));

    CHECK_EQ(world.get_component<PointLight>(light_a).intensity, doctest::Approx(30.0f));
    CHECK_EQ(world.get_component<PointLight>(light_b).intensity, doctest::Approx(30.0f));
    // Unrelated property (color) on Light B MUST remain Blue, NOT overwritten to Red!
    CHECK_EQ(world.get_component<PointLight>(light_b).color.r, doctest::Approx(0.0f));
    CHECK_EQ(world.get_component<PointLight>(light_b).color.b, doctest::Approx(1.0f));
    CHECK(pl_desc->fields_equal(world, SceneNode(light_a), SceneNode(light_b), *intensity_idx));
    CHECK_FALSE(pl_desc->fields_equal(world, SceneNode(light_a), SceneNode(light_b), *color_idx));

    // Undo restores light_b intensity to 20 while keeping color Blue
    REQUIRE(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<PointLight>(light_b).intensity, doctest::Approx(20.0f));
    CHECK_EQ(world.get_component<PointLight>(light_b).color.b, doctest::Approx(1.0f));

    // 2. H4 regression: reflected Mesh mutation via notify_modified invalidates retained RenderWorld immediately
    SpawnParams cube_params{};
    cube_params.name = "NotifyMeshCube";
    auto cube        = harness.scene_manager().spawn_cube(cube_params);
    REQUIRE((cube.entity != entt::null));
    REQUIRE(harness.step(3));

    const ComponentDescriptor* mesh_desc = nullptr;
    for (const auto& c : scripting->get_components()) {
        if (c.name && StringView(c.name) == "Mesh") {
            mesh_desc = &c;
            break;
        }
    }
    REQUIRE(mesh_desc != nullptr);
    REQUIRE(mesh_desc->notify_modified != nullptr);

    constexpr AssetID custom_mat_guid = 0xCAFEBABE00000042ULL;
    MaterialAsset     custom_mat{};
    custom_mat.shader_id        = "lyra:Standard";
    custom_mat.roughness_factor = 0.25f;
    render_world->register_material(custom_mat_guid, custom_mat);

    // Mutate Mesh::material directly (like generated inspect_fields does) and notify via descriptor
    world.get_component<Mesh>(cube).material = MaterialAssetHandle(custom_mat_guid);
    mesh_desc->notify_modified(world, cube);
    REQUIRE(harness.step(2));

    bool       saw_updated_mat = false;
    const uint cube_id         = static_cast<uint>(entt::to_integral(cube.entity));
    for (const auto& m : render_world->get_scene().meshes) {
        if (m.instance_id == cube_id && m.material.guid == custom_mat_guid) {
            saw_updated_mat = true;
            CHECK_EQ(m.material_params.roughness, doctest::Approx(0.25f));
            break;
        }
    }
    CHECK(saw_updated_mat);
}

TEST_CASE("editor::inspector::dirty_asset_survives_rename_and_move")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& inspector = harness.editor().inspector;
    auto& selection = harness.selection();
    auto& ams       = harness.asset_server();
    Path  assets    = harness.project().get_assets_root();

    Path          orig_path = assets / "MoveDirtyOrig.material";
    MaterialAsset mat_disk{};
    mat_disk.shader_id        = "lyra:Standard";
    mat_disk.roughness_factor = 0.7f;
    REQUIRE(ams.save_asset(mat_disk, orig_path.string().c_str()).has_value());

    constexpr AssetID mat_guid = 0xBEEF000012340099ULL;
    {
        std::ofstream imp(orig_path.string() + ".import");
        imp << "{\"guid\": " << mat_guid << ", \"type\": \"MaterialAsset\"}\n";
    }
    ams.register_asset_entry(mat_guid, Path("app://MoveDirtyOrig.material"), MaterialAsset::type);
    REQUIRE_EQ(ams.get_guid("app://MoveDirtyOrig.material"), mat_guid);

    // 1. Inspect and make an unsaved edit
    REQUIRE(inspector.inspect_asset(ctx, orig_path, "app://MoveDirtyOrig.material"));
    REQUIRE(inspector.set_inspected_material_param(ctx, "roughness", 0.15f));
    CHECK(inspector.is_inspected_asset_dirty());
    CHECK_EQ(inspector.dirty_asset_count(), 1u);

    // 2. Switch selection away so the dirty doc stays in cache
    harness.dialogs().push_confirm(true);
    Entity e = create_empty_entity(ctx);
    selection.select_only(e);
    REQUIRE(harness.step(1));
    CHECK_FALSE(inspector.is_inspecting_asset());
    CHECK_EQ(inspector.dirty_asset_count(), 1u);

    // 3. Move & rename the asset on disk via AssetServer (R7)
    Path moved_dir  = assets / "MovedMaterials";
    Path moved_path = moved_dir / "MoveDirtyRenamed.material";
    REQUIRE(ams.move_asset(orig_path, moved_path).has_value());
    REQUIRE_FALSE(fs::exists(orig_path));
    REQUIRE(fs::exists(moved_path));
    CHECK_EQ(ams.get_guid("app://MovedMaterials/MoveDirtyRenamed.material"), mat_guid);

    // 4. Inspect moved asset: GUID-keyed cache must restore the unsaved 0.15 roughness instead of reloading 0.7
    REQUIRE(inspector.inspect_asset(ctx, moved_path, "app://MovedMaterials/MoveDirtyRenamed.material"));
    REQUIRE(inspector.get_inspected_material() != nullptr);
    CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.15f));
    CHECK(inspector.is_inspected_asset_dirty());
    CHECK_EQ(inspector.dirty_asset_count(), 1u);

    // 5. Saving writes to the moved path and must NOT recreate the old path
    REQUIRE(inspector.save_inspected_asset(ctx));
    CHECK_FALSE(inspector.has_dirty_assets());
    CHECK(fs::exists(moved_path));
    CHECK_FALSE(fs::exists(orig_path));

    // Re-inspect fresh from disk (no dirty cache entry) to confirm persisted roughness value
    selection.select_only(e);
    REQUIRE(harness.step(1));
    REQUIRE(inspector.inspect_asset(ctx, moved_path, "app://MovedMaterials/MoveDirtyRenamed.material"));
    REQUIRE(inspector.get_inspected_material() != nullptr);
    CHECK_FALSE(inspector.is_inspected_asset_dirty());
    CHECK_EQ(inspector.get_inspected_material()->roughness_factor, doctest::Approx(0.15f));
}

TEST_CASE("editor::inspector::single_mutation_notification_and_multi_selection_idle_scalability")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx       = harness.context();
    auto& world     = harness.world();
    auto& inspector = harness.editor().inspector;
    auto& selection = harness.selection();
    auto& truth     = harness.editor().session.truth;
    auto  scripting = ctx.services.try_get<ScriptLayer*>();
    auto  root      = harness.scene_manager().get_active()->root;
    REQUIRE(scripting != nullptr);

    // 1. 4.2 regression: a single reflected component edit produces exactly ONE EnTT on_update notification
    struct UpdateCounter
    {
        int  count = 0;
        void on_update(entt::registry&, entt::entity)
        {
            ++count;
        }
    };

    Entity light_a                                     = create_point_light_entity(ctx, root);
    Entity light_b                                     = create_point_light_entity(ctx, root);
    world.get_component<PointLight>(light_a).intensity = 50.0f;
    world.get_component<PointLight>(light_b).intensity = 10.0f;

    auto pl_desc = find_descriptor(*scripting, "PointLight");
    REQUIRE(pl_desc != nullptr);
    auto intensity_idx = inspector.find_component_field_index(*pl_desc, "intensity");
    REQUIRE(intensity_idx.has_value());

    UpdateCounter pl_counter{};
    world.registry.on_update<PointLight>().connect<&UpdateCounter::on_update>(pl_counter);
    Entity pair[]   = {light_a, light_b};
    uint   fields[] = {*intensity_idx};
    REQUIRE(inspector.batch_copy_component_fields(ctx, pair, "PointLight", fields));
    world.registry.on_update<PointLight>().disconnect<&UpdateCounter::on_update>(pl_counter);
    CHECK_EQ(pl_counter.count, 1);

    // Also verify BindGen inspect_fields emits exactly one on_update<Mesh> when a field changes
    Entity mesh_e = create_empty_entity(ctx, root);
    world.add_component<Mesh>(SceneNode(mesh_e));
    auto mesh_desc = find_descriptor(*scripting, "Mesh");
    REQUIRE(mesh_desc != nullptr);
    REQUIRE(mesh_desc->inspect_fields != nullptr);

    g_one_shot_inspect_env = OneShotInspectEnv{
        .world   = &world,
        .entity  = mesh_e,
        .desc    = mesh_desc,
        .fired   = false,
        .changed = false,
    };
    UpdateCounter mesh_counter{};
    world.registry.on_update<Mesh>().connect<&UpdateCounter::on_update>(mesh_counter);
    harness.app().bind<AppEvent::UPDATE, &run_one_shot_mesh_inspect>();
    REQUIRE(harness.step(1));
    g_one_shot_inspect_env.world = nullptr;
    world.registry.on_update<Mesh>().disconnect<&UpdateCounter::on_update>(mesh_counter);
    CHECK(g_one_shot_inspect_env.fired);
    CHECK(g_one_shot_inspect_env.changed);
    REQUIRE(g_one_shot_inspect_env.before != nullptr);
    CHECK_NE(static_cast<const Mesh*>(g_one_shot_inspect_env.before.get())->mesh.guid, 0xABCD0001ULL);
    CHECK_EQ(world.get_component<Mesh>(mesh_e).mesh.guid, 0xABCD0001ULL);
    g_one_shot_inspect_env.before.reset();
    CHECK_EQ(mesh_counter.count, 1);

    // 2. S2 regression: inspecting 1,000 selected entities for idle frames performs zero history captures and stays fast
    truth.reset();
    selection.clear();
    Vector<Entity> many;
    many.reserve(1000u);
    for (usize i = 0; i < 1000u; ++i) {
        Entity e = world.create("BulkLight");
        world.add_child(root, SceneNode(e));
        world.add_component<PointLight>(SceneNode(e), PointLight{.intensity = static_cast<float>(i + 1u)});
        many.push_back(e);
    }
    selection.entities                               = many;
    selection.node                                   = SceneNode(many.front());
    harness.editor().panel_visibility.show_inspector = true;

    // Warm up 1 frame, then measure 10 idle inspector frames with direct capture instrumentation (M5)
    REQUIRE(harness.step(1));
    usize history_before = truth.history_size();
    truth.reset_metrics();
    snapshot_metrics = {};
    auto probe       = pl_desc->snapshot(world, SceneNode(many.front()));
    REQUIRE(probe != nullptr);
    CHECK_EQ(snapshot_metrics.allocations, 1u);
    CHECK_EQ(snapshot_metrics.bytes, sizeof(PointLight));
    snapshot_metrics = {};

    auto t0 = std::chrono::steady_clock::now();
    REQUIRE(harness.step(10));
    auto   t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    CHECK_EQ(truth.history_size(), history_before);
    CHECK_EQ(truth.capture_entity_count(), 0u);
    CHECK_EQ(truth.copied_payload_bytes(), 0u);
    CHECK_EQ(snapshot_metrics.allocations, 0u);
    CHECK_EQ(snapshot_metrics.bytes, 0u);
    CHECK_LT(ms, 1000.0);
    selection.select_only(many.front());
    REQUIRE(harness.step(1));
    snapshot_metrics = {};
    REQUIRE(harness.step(10));
    CHECK_EQ(snapshot_metrics.allocations, 0u);
    CHECK_EQ(snapshot_metrics.bytes, 0u);

    selection.clear();
    for (Entity e : many) {
        world.destroy_tree(SceneNode(e));
    }
}

TEST_CASE("editor::inspector::dirty_import_metadata_move_standalone_services_and_picker_index")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto& ams          = harness.asset_server();
    auto& truth        = harness.editor().session.truth;
    auto  scripting    = ctx.services.try_get<ScriptLayer*>();
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    Path  assets       = harness.project().get_assets_root();
    REQUIRE(scripting != nullptr);
    REQUIRE(render_world != nullptr);

    // 1. M2 & D2: Standalone AssetDocumentManager (no InspectorView required) tracks material + .import without GUID collision,
    //             resolves current path on save after move without reopening, and rolls back RenderWorld preview on discard.
    {
        AssetDocumentManager docs;
        Path                 orig_mat = assets / "MetaMoveTest.material";
        Path                 orig_imp = Path(orig_mat.string() + ".import");

        MaterialAsset mat{};
        mat.shader_id        = "lyra:Standard";
        mat.roughness_factor = 0.6f;
        REQUIRE(ams.save_asset(mat, orig_mat.string().c_str()).has_value());

        constexpr AssetID doc_guid = 0xCAFE000099990001ULL;
        {
            std::ofstream f(orig_imp);
            f << "{\"guid\": " << doc_guid << ", \"type\": \"MaterialAsset\", \"tag\": \"v1\"}\n";
        }
        ams.register_asset_entry(doc_guid, Path("app://MetaMoveTest.material"), MaterialAsset::type);

        // Open and dirty BOTH the material document AND its .import metadata document (same GUID, distinct kind keys!)
        REQUIRE(docs.open(ctx, orig_mat, "app://MetaMoveTest.material"));
        REQUIRE(docs.set_material_param(ctx, "roughness", 0.22f));
        REQUIRE(docs.set_import_metadata_field("inline_tag", 42));
        CHECK_EQ(docs.dirty_count(), 1u);

        REQUIRE(docs.open(ctx, orig_imp, "app://MetaMoveTest.material"));
        REQUIRE(docs.set_import_metadata_field("tag", "v2_edited"));
        CHECK_EQ(docs.dirty_count(), 2u); // MUST NOT collide despite identical GUID!

        REQUIRE(docs.resume_dirty(ctx));
        CHECK(docs.active().kind == InspectedAssetKind::MATERIAL);
        // Move the asset on disk while BOTH documents are dirty, then call save_all_dirty() WITHOUT reopening!
        Path moved_dir = assets / "Relocated";
        Path moved_mat = moved_dir / "MetaMoveTest_Moved.material";
        Path moved_imp = Path(moved_mat.string() + ".import");
        REQUIRE(ams.move_asset(orig_mat, moved_mat).has_value());
        REQUIRE_FALSE(fs::exists(orig_mat));
        REQUIRE_FALSE(fs::exists(orig_imp));

        REQUIRE(docs.save_all_dirty(ctx));
        CHECK_EQ(docs.dirty_count(), 0u);
        // Old paths MUST NOT be recreated
        CHECK_FALSE(fs::exists(orig_mat));
        CHECK_FALSE(fs::exists(orig_imp));
        REQUIRE(fs::exists(moved_mat));
        REQUIRE(fs::exists(moved_imp));

        // Verify BOTH moved files contain their respective saved edits
        {
            std::ifstream f(moved_imp);
            JSON          j = JSON::parse(f);
            CHECK_EQ(j.value("tag", String("")), "v2_edited");
            CHECK_EQ(j.value("inline_tag", 0), 42);
        }
        AssetDocumentManager verifier;
        REQUIRE(verifier.open(ctx, moved_mat, "app://Relocated/MetaMoveTest_Moved.material"));
        CHECK_EQ(verifier.active().material.roughness_factor, doctest::Approx(0.22f));

        REQUIRE(verifier.set_import_metadata_field("inline", 12));
        REQUIRE(verifier.save_active(ctx));
        CHECK_FALSE(verifier.has_dirty());
        {
            std::ifstream f(moved_imp);
            CHECK_EQ(JSON::parse(f).value("inline", 0), 12);
        }

        // Verify key deletion in 3-way .import merge is persisted to disk
        verifier.active().import_json.erase("inline");
        verifier.active().import_dirty = true;
        verifier.sync_active_dirty_doc();
        REQUIRE(verifier.save_active(ctx));
        {
            std::ifstream f(moved_imp);
            CHECK_FALSE(JSON::parse(f).contains("inline"));
        }

        // Verify conflicting edits to the same .import key across source and sidecar docs are rejected
        {
            AssetDocumentManager conflict_docs;
            REQUIRE(conflict_docs.open(ctx, moved_mat, "app://Relocated/MetaMoveTest_Moved.material"));
            REQUIRE(conflict_docs.set_import_metadata_field("tag", "from_material"));
            REQUIRE(conflict_docs.open(ctx, moved_imp, "app://Relocated/MetaMoveTest_Moved.material"));
            REQUIRE(conflict_docs.set_import_metadata_field("tag", "from_sidecar"));
            CHECK_FALSE(conflict_docs.save_all_dirty(ctx));
            CHECK_EQ(conflict_docs.dirty_count(), 1u);
            REQUIRE(conflict_docs.resume_dirty(ctx));
            CHECK_NE(conflict_docs.active().status_notice.find("Conflicting"), String::npos);
            conflict_docs.discard_all_dirty(ctx);
            CHECK_EQ(conflict_docs.dirty_count(), 0u);
        }

        // Verify discard_all_dirty reverts active PIPELINE edits even when import_dirty is false
        {
            Path          pipe_path = assets / "DiscardPipe.pipeline";
            PipelineAsset pipe{};
            pipe.primitive.cull_mode = GPUCullMode::BACK;
            {
                std::ofstream out(pipe_path, std::ios::trunc);
                out << pipe.serialize_toml();
            }
            AssetDocumentManager pipe_docs;
            REQUIRE(pipe_docs.open(ctx, pipe_path, "app://DiscardPipe.pipeline"));
            CHECK_EQ(pipe_docs.active().pipeline.primitive.cull_mode, GPUCullMode::BACK);
            pipe_docs.active().pipeline.primitive.cull_mode = GPUCullMode::FRONT;
            pipe_docs.active().dirty                        = true;
            pipe_docs.sync_active_dirty_doc();
            pipe_docs.discard_all_dirty(ctx);
            CHECK_FALSE(pipe_docs.has_dirty());
            CHECK_EQ(pipe_docs.active().pipeline.primitive.cull_mode, GPUCullMode::BACK);
        }
        auto cube                                = harness.scene_manager().spawn_cube(SpawnParams{});
        world.get_component<Mesh>(cube).material = MaterialAssetHandle(doc_guid);
        world.registry.patch<Mesh>(cube.entity);
        REQUIRE(harness.step(2));
        auto verify_roughness = [&](float expected) {
            REQUIRE(harness.step(2));
            bool found = false;
            for (const auto& mesh : render_world->get_scene().meshes) {
                if (mesh.instance_id == static_cast<uint>(entt::to_integral(cube.entity))) {
                    CHECK_EQ(mesh.material_params.roughness, doctest::Approx(expected));
                    found = true;
                }
            }
            CHECK(found);
        };
        // Preview rollback on discard_all_dirty() without mounting InspectorView
        REQUIRE(verifier.set_material_param(ctx, "roughness", 0.99f));
        CHECK_EQ(verifier.active().material.roughness_factor, doctest::Approx(0.99f));
        verify_roughness(0.99f);
        verifier.discard_all_dirty(ctx);
        verify_roughness(0.22f);
        CHECK_EQ(verifier.active().material.roughness_factor, doctest::Approx(0.22f));
        CHECK_FALSE(verifier.has_dirty());
    }

    // 2. D2: Standalone ComponentEditSession coalesces continuous edits without InspectorView
    {
        ComponentEditSession session;
        Entity               e1                       = create_point_light_entity(ctx);
        Entity               e2                       = create_point_light_entity(ctx);
        world.get_component<PointLight>(e1).intensity = 10.0f;
        world.get_component<PointLight>(e2).intensity = 20.0f;
        auto pl_desc                                  = find_descriptor(*scripting, "PointLight");
        REQUIRE(pl_desc != nullptr);

        Entity pair[] = {e1, e2};
        auto   mixed  = ComponentEditSession::compute_mixed_fields(world, *pl_desc, pair);
        auto   idx    = harness.editor().inspector.find_component_field_index(*pl_desc, "intensity");
        REQUIRE(idx.has_value());
        CHECK(mixed[*idx]);

        usize before_hist                             = truth.history_size();
        auto  pre_snap                                = pl_desc->snapshot(world, SceneNode(e1));
        world.get_component<PointLight>(e1).intensity = 55.0f;
        session.begin_multi(ctx, world, pair, *pl_desc, pre_snap, "Coalesced Multi", true);
        world.get_component<PointLight>(e2).intensity = 55.0f;
        // Second drag frame stays coalesced in the same session
        world.get_component<PointLight>(e1).intensity = 77.0f;
        world.get_component<PointLight>(e2).intensity = 77.0f;
        session.begin_multi(ctx, world, pair, *pl_desc, nullptr, "Coalesced Multi", true);
        session.flush(ctx, world);

        CHECK_EQ(truth.history_size(), before_hist + 1u);
        REQUIRE(truth.undo(ctx));
        CHECK_EQ(world.get_component<PointLight>(e1).intensity, doctest::Approx(10.0f));
        CHECK_EQ(world.get_component<PointLight>(e2).intensity, doctest::Approx(20.0f));
    }

    // 3. S1: EditorAssetPickerState indexes compatible assets outside draw loop (0 idle scans; invalidates on import/move)
    {
        auto& picker = harness.editor().inspector.get_asset_picker();
        picker.invalidate_cache();
        picker.reset_disk_scan_count();

        const auto& initial_list = picker.get_compatible_assets(ctx, MaterialAsset::type);
        CHECK_EQ(picker.get_disk_scan_count(), 1u);
        (void)initial_list;

        // 5 idle repeated queries trigger ZERO additional directory walks
        for (int i = 0; i < 5; ++i) {
            (void)picker.get_compatible_assets(ctx, MaterialAsset::type);
        }
        CHECK_EQ(picker.get_disk_scan_count(), 1u);

        // Creating/saving a new material bumps AssetServer revision -> picker refreshes once and includes the new asset
        Path          fresh_mat = assets / "FreshIndexed.material";
        MaterialAsset m{};
        m.shader_id = "lyra:Standard";
        REQUIRE(ams.save_asset(m, fresh_mat.string().c_str()).has_value());

        const auto& refreshed = picker.get_compatible_assets(ctx, MaterialAsset::type);
        CHECK_EQ(picker.get_disk_scan_count(), 2u);
        bool found_fresh = false;
        for (const auto& entry : refreshed) {
            if (entry.display_name == "FreshIndexed.material") {
                found_fresh = true;
                break;
            }
        }
        CHECK(found_fresh);
        // Exercise an import with no cooker or watcher notification.
        Path raw = harness.project().get_root() / "External.material";
        REQUIRE(fs::copy_file(fresh_mat, raw));
        harness.dialogs().push_open_file(raw);
        REQUIRE(harness.editor().files.action_import_file());
        const auto& imported = picker.get_compatible_assets(ctx, MaterialAsset::type);
        CHECK(std::any_of(imported.begin(), imported.end(), [](const auto& entry) {
            return entry.display_name == "External.material";
        }));
        for (uint i = 0; i < 1000; ++i) {
            ams.register_asset_entry(0xFFAC000000000001ULL + i, Path("app://Catalog/Item" + std::to_string(i) + ".material"), MaterialAsset::type);
        }
        Path renamed = assets / "RenamedIndexed.material";
        REQUIRE(ams.move_asset(fresh_mat, renamed).has_value());
        picker.open_for_slot("test", "Materials", 0, MaterialAsset::type, "Material");
        REQUIRE(harness.step(1));
        for (int frame = 0; frame < 100 && !picker.poll_assets(ctx, MaterialAsset::type); ++frame) {
            REQUIRE(harness.step(1));
        }
        auto entries = picker.poll_assets(ctx, MaterialAsset::type);
        REQUIRE(entries != nullptr);
        REQUIRE_GE(entries->size(), 1000u);
        bool found_renamed = false;
        for (const auto& entry : *entries) {
            CHECK_NE(entry.display_name, "FreshIndexed.material");
            if (entry.display_name == "RenamedIndexed.material") found_renamed = true;
        }
        CHECK(found_renamed);
        auto scans = picker.get_disk_scan_count();
        REQUIRE(harness.step(5));
        CHECK_EQ(picker.get_disk_scan_count(), scans);
        picker.close();
    }
}
