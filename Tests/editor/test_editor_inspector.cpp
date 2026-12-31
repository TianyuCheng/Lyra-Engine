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
    CHECK(inspector.batch_set_position(ctx, targets, Vector3(10.0f, 99.0f, 99.0f), 1u << 0));
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(10.0f, 2.0f, 3.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(10.0f, 5.0f, 6.0f));
    CHECK(harness.scene_manager().is_dirty());

    CHECK(ui::command::execute("edit.undo"));
    CHECK_EQ(world.get_component<TransformLocal>(a).position, Vector3(1.0f, 2.0f, 3.0f));
    CHECK_EQ(world.get_component<TransformLocal>(b).position, Vector3(4.0f, 5.0f, 6.0f));

    // batch disable PointLight on both in 1 undo step
    CHECK(inspector.batch_set_component_disabled(ctx, targets, "PointLight", true));
    CHECK(world.any_of<Disabled<PointLight>>(a));
    CHECK(world.any_of<Disabled<PointLight>>(b));
    CHECK(ui::command::execute("edit.undo"));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(a));
    CHECK_FALSE(world.any_of<Disabled<PointLight>>(b));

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
