#include <fstream>
#include <doctest/doctest.h>

#include <Lyra/Assets.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"

using namespace lyra;
using namespace lyra::testing;

static void set_browser_panel_bounds(AppContext&)
{
    ui::set_next_panel_bounds(Vector2(0.0f, 0.0f), Vector2(800.0f, 600.0f));
}

TEST_CASE("editor::renderer::no_camera_fallback_and_recovery")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();

    // destroy every camera in the scene -> EditorRenderer must fall back cleanly to ClearPass
    Vector<Entity> cameras;
    for (auto e : world.registry.view<Camera>()) {
        cameras.push_back(e);
    }
    for (auto e : cameras) {
        world.destroy_tree(SceneNode(e));
    }
    CHECK_EQ(world.registry.view<Camera>().size(), 0);

    REQUIRE(harness.step(4));
    CHECK(harness.gui().has_draw_data());

    // adding a new camera restores normal rendering cleanly
    auto new_cam = world.create("RecoveredCamera");
    world.add_component<Camera>(new_cam);
    REQUIRE(harness.step(4));
    CHECK_EQ(world.registry.view<Camera>().size(), 1);
    CHECK(harness.gui().has_draw_data());
}

TEST_CASE("editor::renderer::switch_backend_forward_and_deferred")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& rm = harness.renderer_manager();
    REQUIRE(rm.has_active_renderer());
    CHECK_EQ(rm.get_active_backend().value_or(RendererBackend::DEFERRED), RendererBackend::FORWARD);

    auto switched = rm.switch_renderer(harness.context(), RendererBackend::DEFERRED);
    REQUIRE(switched.has_value());
    CHECK_EQ(rm.get_active_backend().value_or(RendererBackend::FORWARD), RendererBackend::DEFERRED);
    REQUIRE(harness.step(3));

    auto back = rm.switch_renderer(harness.context(), RendererBackend::FORWARD);
    REQUIRE(back.has_value());
    CHECK_EQ(rm.get_active_backend().value_or(RendererBackend::DEFERRED), RendererBackend::FORWARD);
    REQUIRE(harness.step(3));
}

TEST_CASE("editor::inspector::component_rendering_and_stale_selection_safety")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& world = harness.world();

    // select an entity carrying multiple core components and step frames
    auto entity = world.create("MultiComponentEntity");
    world.add_component<Camera>(entity);
    world.add_component<DirectionalLight>(entity);
    world.add_component<Sun>(entity);
    world.add_component<PointLight>(entity);
    world.add_component<SpotLight>(entity);

    harness.selection().node = SceneNode(entity);
    REQUIRE(harness.step(3));
    CHECK((harness.selection().node.entity == entity));

    // destroy the selected entity while Inspector & Hierarchy are active -> must not crash and must clear stale selection
    world.destroy_tree(SceneNode(entity));
    REQUIRE(harness.step(2));
    CHECK((harness.selection().node.entity == entt::null));
}

TEST_CASE("editor::asset_browser::os_file_drop_app_and_sys_domains")
{
    // mount AssetBrowserView standalone (no docking tab bar) so hovering the panel is unambiguous
    EditorTestHarness harness(EditorTestConfig{.width = 800, .height = 600, .docking = false, .mount_editor = false});

    GUIDescriptor gui_desc{};
    gui_desc.window    = harness.window_handle();
    gui_desc.surface   = *harness.context().services.get<GPUSurface*>();
    gui_desc.compiler  = *harness.context().services.get<Compiler*>();
    gui_desc.docking   = false;
    gui_desc.viewports = false;
    gui_desc.width     = 800;
    gui_desc.height    = 600;
    gui_desc.layout_path.clear();

    UILayer          ui_layer(gui_desc);
    AssetBrowserView browser(harness.project().get_assets_root(), harness.project().get_engine_assets_root());
    harness.app().bind(ui_layer);
    harness.app().bind<AppEvent::UPDATE, &set_browser_panel_bounds>();
    harness.app().bind(browser);

    REQUIRE(harness.step(3));

    // create a temporary external source file to drop into the browser
    Path dropped_src = fs::temp_directory_path() / "lyra_editor_dropped_test.txt";
    {
        std::ofstream out(dropped_src);
        out << "hello-dropped-asset";
    }

    harness.move_mouse(Vector2(400.0f, 300.0f));
    REQUIRE(harness.step(2));

    // 1. dropping into App domain copies the file into project Assets/
    String  dropped_str = dropped_src.string();
    CString files[]     = {dropped_str.c_str()};
    mockwindow::push_file_drop(harness.window_handle(), files);
    REQUIRE(harness.step(2));

    Path expected_dst = harness.project().get_assets_root() / dropped_src.filename();
    CHECK(fs::exists(expected_dst));

    // 2. dropping into read-only Sys domain triggers a Warning alert and does not copy
    browser.switch_domain(AssetBrowserDomain::Sys);
    REQUIRE(harness.step(2));

    Path dropped_sys_src = fs::temp_directory_path() / "lyra_editor_dropped_sys_test.txt";
    {
        std::ofstream out(dropped_sys_src);
        out << "should-not-copy";
    }

    harness.dialogs().clear_recorded();
    String  dropped_sys_str = dropped_sys_src.string();
    CString sys_files[]     = {dropped_sys_str.c_str()};
    mockwindow::push_file_drop(harness.window_handle(), sys_files);
    REQUIRE(harness.step(2));

    REQUIRE_EQ(harness.dialogs().recorded.size(), 1);
    CHECK_EQ(harness.dialogs().recorded[0].kind, "alert");
    CHECK_EQ(harness.dialogs().recorded[0].role, ui::StatusRole::Warning);
    CHECK_FALSE(fs::exists(harness.project().get_engine_assets_root() / dropped_sys_src.filename()));

    // shutdown Application callbacks while local ui_layer/browser are still alive
    harness.app().shutdown();

    std::error_code ec;
    fs::remove(dropped_src, ec);
    fs::remove(dropped_sys_src, ec);
}

TEST_CASE("editor::hot_reload::mesh_texture_material_and_shader_invalidation")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto& ams          = harness.asset_server();
    auto  render_layer = ctx.services.try_get<RenderLayer*>();
    auto  geom_cache   = ctx.services.try_get<GeometryCache*>();
    auto  tex_table    = ctx.services.try_get<MaterialTextureTable*>();
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    REQUIRE(render_layer != nullptr);
    REQUIRE(geom_cache != nullptr);
    REQUIRE(tex_table != nullptr);
    REQUIRE(render_world != nullptr);

    // 1. GeometryCache overloaded invalidate(MeshAssetHandle) via RenderLayer::on_asset_reloaded
    constexpr AssetID mesh_guid  = 0xDEADBEEF00000001ULL;
    const MeshAsset*  cube_proto = find_procedural_mesh(PROCEDURAL_CUBE_GUID);
    REQUIRE(cube_proto != nullptr);

    MeshAssetHandle mesh_handle(mesh_guid);
    REQUIRE(geom_cache->acquire(mesh_handle, *cube_proto, GeometryForm::INDEXED) != nullptr);
    CHECK(geom_cache->contains(mesh_handle));

    render_layer->on_asset_reloaded(mesh_guid, MeshAsset::type);
    CHECK_FALSE(geom_cache->contains(mesh_handle));
    REQUIRE(harness.step(2));

    // 2. MaterialTextureTable upload, live reload (preserving slot + ResourceRetire), and invalidation
    constexpr AssetID tex_guid = 0xDEADBEEF00000002ULL;
    TextureAsset      tex_v1{};
    tex_v1.format = GPUTextureFormat::RGBA8UNORM;
    tex_v1.binary.assign(2 * 2 * 4, 0x80u);
    tex_v1.subresources.push_back(TextureAsset::Subresource{.offset = 0, .pitch = 2 * 4, .width = 2, .height = 2});

    uint slot_v1 = tex_table->upload_texture(tex_guid, tex_v1);
    CHECK_NE(slot_v1, MaterialTextureTable::INVALID_TEXTURE_INDEX);
    CHECK_EQ(tex_table->lookup(tex_guid), slot_v1);

    TextureAsset tex_v2 = tex_v1;
    tex_v2.binary.assign(2 * 2 * 4, 0xFFu);
    CHECK(tex_table->reload_texture(tex_guid, tex_v2));
    CHECK_EQ(tex_table->lookup(tex_guid), slot_v1); // in-place slot update
    REQUIRE(harness.step(2));

    CHECK(tex_table->invalidate_texture(tex_guid));
    CHECK_EQ(tex_table->lookup(tex_guid), MaterialTextureTable::INVALID_TEXTURE_INDEX);

    // 3. End-to-end AssetServer::reload_asset -> RenderLayer::on_asset_reloaded -> RenderWorld re-pack
    Path          mat_path = harness.project().get_assets_root() / "hot_reload_live.material";
    MaterialAsset mat_v1{};
    mat_v1.shader_id        = "lyra:Standard";
    mat_v1.roughness_factor = 0.9f;
    mat_v1.metallic_factor  = 0.1f;
    REQUIRE(ams.save_asset(mat_v1, mat_path.string().c_str()).has_value());
    constexpr AssetID mat_guid = 0xDEADBEEF00000003ULL;
    ams.register_asset_entry(mat_guid, Path("app://hot_reload_live.material"), MaterialAsset::type);

    auto mat_handle_res = ams.load_asset<MaterialAsset>("app://hot_reload_live.material");
    REQUIRE(mat_handle_res.has_value());
    CHECK_EQ(mat_handle_res->guid, mat_guid);

    SpawnParams cube_params{};
    cube_params.name = "HotReloadCube";
    auto cube        = harness.scene_manager().spawn_cube(cube_params);
    REQUIRE((cube.entity != entt::null));
    world.get_component<Mesh>(cube).material = *mat_handle_res;
    REQUIRE(harness.step(3));

    auto find_cube_roughness = [&]() -> Optional<float> {
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.material.guid == mat_guid) {
                return m.material_params.roughness;
            }
        }
        return std::nullopt;
    };

    auto r1 = find_cube_roughness();
    REQUIRE(r1.has_value());
    CHECK_EQ(*r1, doctest::Approx(0.9f));

    // overwrite .material on disk and trigger AssetServer hot-reload
    MaterialAsset mat_v2    = mat_v1;
    mat_v2.roughness_factor = 0.15f;
    REQUIRE(ams.save_asset(mat_v2, mat_path.string().c_str()).has_value());

    ulong prev_reloads = render_layer->get_hot_reload_count();
    ams.reload_asset(mat_guid);

    // poll frames until async AssetServer reload dispatches to RenderLayer on the main thread
    bool received_reload = false;
    for (int i = 0; i < 60; ++i) {
        REQUIRE(harness.step(1));
        if (render_layer->get_hot_reload_count() > prev_reloads) {
            received_reload = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    REQUIRE(received_reload);
    REQUIRE(harness.step(2));

    auto r2 = find_cube_roughness();
    REQUIRE(r2.has_value());
    CHECK_EQ(*r2, doctest::Approx(0.15f));

    // 4. MaterialShader & Pipeline hot-reload invalidates pipelines via ResourceRetire and rebuilds cleanly
    render_layer->on_asset_reloaded(0, MaterialShaderAsset::type);
    REQUIRE(harness.step(3));
    render_layer->on_asset_reloaded(0, PipelineAsset::type);
    REQUIRE(harness.step(3));
    CHECK(harness.gui().has_draw_data());
}

TEST_CASE("editor::hot_reload::live_retained_mesh_and_compressed_bc_texture")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto  render_layer = ctx.services.try_get<RenderLayer*>();
    auto  geom_cache   = ctx.services.try_get<GeometryCache*>();
    auto  tex_table    = ctx.services.try_get<MaterialTextureTable*>();
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    REQUIRE(render_layer != nullptr);
    REQUIRE(geom_cache != nullptr);
    REQUIRE(tex_table != nullptr);
    REQUIRE(render_world != nullptr);

    // 1. C1 regression: two stationary entities sharing an already-available mesh (requested_mesh_guid == 0)
    SpawnParams p1{};
    p1.name     = "SharedCubeA";
    p1.position = Vector3(-2.0f, 0.0f, 0.0f);
    auto cube_a = harness.scene_manager().spawn_cube(p1);
    REQUIRE((cube_a.entity != entt::null));

    SpawnParams p2{};
    p2.name     = "SharedCubeB";
    p2.position = Vector3(2.0f, 0.0f, 0.0f);
    auto cube_b = harness.scene_manager().spawn_cube(p2);
    REQUIRE((cube_b.entity != entt::null));

    REQUIRE(harness.step(3));

    MeshAssetHandle cube_handle(PROCEDURAL_CUBE_GUID);
    CHECK(geom_cache->contains(cube_handle));

    auto count_entities_in_scene = [&](Entity a, Entity b) -> uint {
        uint       found = 0;
        const uint id_a  = static_cast<uint>(entt::to_integral(a));
        const uint id_b  = static_cast<uint>(entt::to_integral(b));
        bool       has_a = false;
        bool       has_b = false;
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.instance_id == id_a) has_a = true;
            if (m.instance_id == id_b) has_b = true;
        }
        if (has_a) ++found;
        if (has_b) ++found;
        return found;
    };
    REQUIRE_EQ(count_entities_in_scene(cube_a.entity, cube_b.entity), 2u);

    // Trigger live mesh hot-reload: must detach geometry pointers before freeing cache entry
    // and re-enqueue BOTH stationary records on the next frame (even though dirty_assets was set).
    render_layer->on_asset_reloaded(PROCEDURAL_CUBE_GUID, MeshAsset::type);
    CHECK_FALSE(geom_cache->contains(cube_handle));

    REQUIRE(harness.step(2));
    CHECK(geom_cache->contains(cube_handle));
    CHECK_EQ(count_entities_in_scene(cube_a.entity, cube_b.entity), 2u);

    // Verify subsequent transform update on reloaded retained mesh works cleanly without dangling pointer
    world.registry.patch<TransformLocal>(cube_a.entity, [](TransformLocal& tl) {
        tl.position.y += 1.5f;
        tl.flags.set(TransformFlag::LOCAL_DIRTY);
    });
    REQUIRE(harness.step(2));
    CHECK_EQ(count_entities_in_scene(cube_a.entity, cube_b.entity), 2u);

    // 2. H9 regression: BC1 compressed multi-mip texture (8x8 -> 4x4 -> 2x2) upload, reload & truncation guard
    constexpr AssetID bc_guid = 0xDEADBEEF00000010ULL;
    TextureAsset      bc_v1{};
    bc_v1.format = GPUTextureFormat::BC1_RGBA_UNORM;
    // mip0: 8x8 (2x2 blocks -> pitch=16, 2 block rows = 32 bytes)
    // mip1: 4x4 (1x1 blocks -> pitch=8,  1 block row  =  8 bytes)
    // mip2: 2x2 (1x1 blocks -> pitch=8,  1 block row  =  8 bytes)
    bc_v1.binary.assign(32u + 8u + 8u, 0x5Au);
    bc_v1.subresources.push_back(TextureAsset::Subresource{.offset = 0u, .pitch = 16u, .width = 8u, .height = 8u});
    bc_v1.subresources.push_back(TextureAsset::Subresource{.offset = 32u, .pitch = 8u, .width = 4u, .height = 4u});
    bc_v1.subresources.push_back(TextureAsset::Subresource{.offset = 40u, .pitch = 8u, .width = 2u, .height = 2u});

    const uint bc_slot = tex_table->upload_texture(bc_guid, bc_v1);
    CHECK_NE(bc_slot, MaterialTextureTable::INVALID_TEXTURE_INDEX);
    CHECK_EQ(tex_table->lookup(bc_guid), bc_slot);

    TextureAsset bc_v2 = bc_v1;
    bc_v2.binary.assign(48u, 0xA5u);
    CHECK(tex_table->reload_texture(bc_guid, bc_v2));
    CHECK_EQ(tex_table->lookup(bc_guid), bc_slot);

    // Truncated mip chain must fail cleanly without dropping the existing valid GPU texture slot
    TextureAsset bc_truncated = bc_v1;
    bc_truncated.binary.resize(44u); // mip2 truncated by 4 bytes
    CHECK_FALSE(tex_table->reload_texture(bc_guid, bc_truncated));
    CHECK_EQ(tex_table->lookup(bc_guid), bc_slot);

    REQUIRE(harness.step(2));
    CHECK(tex_table->invalidate_texture(bc_guid));
    CHECK_EQ(tex_table->lookup(bc_guid), MaterialTextureTable::INVALID_TEXTURE_INDEX);
}

TEST_CASE("editor::asset_browser::import_move_duplicate_copy_paste_and_create")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& browser = harness.editor().files;
    Path  assets  = harness.project().get_assets_root();

    // 1. Create Material and Pipeline assets
    REQUIRE(browser.action_create_material("PbrMetal"));
    CHECK(fs::exists(assets / "PbrMetal.material"));

    REQUIRE(browser.action_create_pipeline("CustomForward"));
    CHECK(fs::exists(assets / "CustomForward.pipeline"));

    // 2. Import external file via dialog handler
    Path external_src = fs::temp_directory_path() / "lyra_browser_import_test.txt";
    {
        std::ofstream f(external_src);
        f << "imported-asset-content";
    }
    harness.dialogs().push_open_file(external_src);
    REQUIRE(browser.action_import_file());
    CHECK(fs::exists(assets / "lyra_browser_import_test.txt"));

    // 3. Duplicate selected asset
    REQUIRE(browser.select_asset_file(assets / "PbrMetal.material"));
    REQUIRE(browser.action_duplicate_selected());
    CHECK(fs::exists(assets / "PbrMetal_Copy.material"));

    // 4. Copy & Paste into subfolder + Up navigation
    Path sub_dir = assets / "SubFolder";
    REQUIRE(fs::create_directory(sub_dir));
    REQUIRE(browser.select_asset_file(assets / "CustomForward.pipeline"));
    REQUIRE(browser.action_copy_selected());

    browser.navigate_to(sub_dir, AssetBrowserDomain::App, true);
    REQUIRE(harness.step(1));
    CHECK(browser.can_go_up());
    REQUIRE(browser.action_paste_into_current());
    CHECK(fs::exists(sub_dir / "CustomForward.pipeline"));

    browser.action_navigate_up();
    REQUIRE(harness.step(1));
    CHECK_FALSE(browser.can_go_up());

    // 5. Drag-move asset into subfolder
    REQUIRE(browser.move_asset_to_directory("app://PbrMetal.material", sub_dir));
    CHECK_FALSE(fs::exists(assets / "PbrMetal.material"));
    CHECK(fs::exists(sub_dir / "PbrMetal.material"));

    // 6. Type filter, sort mode, select all & list view mode
    browser.set_type_filter(AssetTypeFilter::MATERIALS);
    browser.set_sort_mode(AssetSortMode::NAME_DESC);
    browser.set_view_mode(AssetViewMode::LIST);
    REQUIRE(harness.step(2));

    browser.action_select_all();
    bool saw_mat_copy = false;
    for (const auto& item : browser.get_selection().items) {
        if (item == "PbrMetal_Copy.material") {
            saw_mat_copy = true;
        }
        CHECK_NE(item, "lyra_browser_import_test.txt");
    }
    CHECK(saw_mat_copy);

    std::error_code ec;
    fs::remove(external_src, ec);
}
TEST_CASE("editor::renderer::targeted_texture_and_shader_invalidation_reverse_index")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ctx          = harness.context();
    auto& world        = harness.world();
    auto  render_world = ctx.services.try_get<RenderWorld*>();
    REQUIRE(render_world != nullptr);

    constexpr AssetID shared_tex_guid = 0x55AA000010000001ULL;
    constexpr AssetID shared_mat_guid = 0x55AA000020000001ULL;
    constexpr AssetID other_mat_guid  = 0x55AA000020000002ULL;

    MaterialAsset shared_mat{};
    shared_mat.shader_id        = "lyra:Standard";
    shared_mat.roughness_factor = 0.4f;
    shared_mat.albedo_map       = TextureAssetHandle(shared_tex_guid);
    shared_mat.set_texture("albedo_map", TextureAssetHandle(shared_tex_guid));
    render_world->register_material(shared_mat_guid, shared_mat);

    MaterialAsset other_mat{};
    other_mat.shader_id        = "lyra:Standard";
    other_mat.roughness_factor = 0.9f;
    render_world->register_material(other_mat_guid, other_mat);

    // Spawn 50 unrelated cubes + 3 cubes sharing shared_mat (referencing shared_tex_guid)
    Vector<Entity> unrelated;
    for (int i = 0; i < 50; ++i) {
        SpawnParams sp{};
        sp.name     = "UnrelatedCube";
        sp.position = Vector3(static_cast<float>(i), 0.0f, -10.0f);
        auto node   = harness.scene_manager().spawn_cube(sp);
        world.get_component<Mesh>(node).material = MaterialAssetHandle(other_mat_guid);
        world.registry.patch<Mesh>(node.entity, [](Mesh&) {});
        unrelated.push_back(node.entity);
    }

    Vector<Entity> dependents;
    for (int i = 0; i < 3; ++i) {
        SpawnParams sp{};
        sp.name     = "SharedTexCube";
        sp.position = Vector3(static_cast<float>(i), 2.0f, 0.0f);
        auto node   = harness.scene_manager().spawn_cube(sp);
        world.get_component<Mesh>(node).material = MaterialAssetHandle(shared_mat_guid);
        world.registry.patch<Mesh>(node.entity, [](Mesh&) {});
        dependents.push_back(node.entity);
    }

    REQUIRE(harness.step(3));

    // S5 regression: invalidating shared_tex_guid scans ONLY the 3 dependent meshes (never the 50 unrelated ones)
    render_world->invalidate_texture(shared_tex_guid);
    CHECK_EQ(render_world->get_last_invalidation_scanned_meshes(), 3u);

    // Update material parameter and step to confirm all 3 dependent meshes update cleanly
    REQUIRE(render_world->set_material_param(shared_mat_guid, "roughness", 0.15f));
    REQUIRE(harness.step(2));

    uint updated_dependents = 0;
    for (Entity e : dependents) {
        const uint eid = static_cast<uint>(entt::to_integral(e));
        for (const auto& m : render_world->get_scene().meshes) {
            if (m.instance_id == eid && m.material.guid == shared_mat_guid) {
                CHECK_EQ(m.material_params.roughness, doctest::Approx(0.15f));
                ++updated_dependents;
            }
        }
    }
    CHECK_EQ(updated_dependents, 3u);
}
