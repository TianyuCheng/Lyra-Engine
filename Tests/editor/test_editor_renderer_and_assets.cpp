#include <ktx.h>
#include <fstream>
#include <doctest/doctest.h>
#include <vulkan/vulkan_core.h>

#include <Lyra/Assets.hpp>
#include <Lyra/JobSystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Components.hpp>

#include "EditorTestHarness.h"
#include "Common/EditorCommands.h"

using namespace lyra;
using namespace lyra::testing;

static void set_browser_panel_bounds(AppContext&)
{
    ui::set_next_panel_bounds(Vector2(0.0f, 0.0f), Vector2(800.0f, 600.0f));
}

static void dispatch_shortcuts_cb(AppContext& context)
{
    ui::command::dispatch_shortcuts();
    render_editor_modals(context);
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

    // KTX2 stores smaller mips first. Exercise the loader's actual offsets and block pitches.
    ktxTextureCreateInfo info{};
    info.vkFormat  = VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    info.baseWidth = info.baseHeight = 8;
    info.baseDepth = info.numFaces = info.numLayers = 1;
    info.numDimensions                              = 2;
    info.numLevels                                  = 3;
    ktxTexture2* texture                            = nullptr;
    REQUIRE_EQ(ktxTexture2_Create(&info, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &texture), KTX_SUCCESS);
    std::fill_n(texture->pData, texture->dataSize, 0x5a);
    auto file    = harness.project().get_assets_root() / "Blocks.ktx2";
    auto written = ktxTexture_WriteToNamedFile(ktxTexture(texture), file.string().c_str());
    ktxTexture_Destroy(ktxTexture(texture));
    REQUIRE_EQ(written, KTX_SUCCESS);
    auto& server = harness.asset_server();
    server.register_asset_entry(bc_guid, Path("app://Blocks.ktx2"), TextureAsset::type);
    auto handle = server.load_asset<TextureAsset>(bc_guid);
    REQUIRE(handle.has_value());
    JobScheduler::wait_idle();
    auto loaded = server.get_asset(*handle);
    REQUIRE(loaded != nullptr);
    CHECK_EQ(loaded->format, bc_v1.format);
    REQUIRE_EQ(loaded->subresources.size(), 3u);
    CHECK_EQ(loaded->subresources[0].pitch, 16u);
    CHECK_EQ(loaded->subresources[2].pitch, 8u);
    const uint bc_slot = tex_table->upload_texture(bc_guid, *loaded);
    server.unload_asset(*handle);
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

TEST_CASE("editor::asset_browser::managed_directory_duplicate_move_and_shortcut_isolation")
{
    {
        EditorTestHarness harness;
        REQUIRE(harness.step(3));

        auto& ams     = harness.asset_server();
        auto& browser = harness.editor().files;
        Path  assets  = harness.project().get_assets_root();

        // 1. H6 regression: duplicating a directory with nested imported assets allocates fresh GUIDs
        Path src_dir    = assets / "PropsPack";
        Path nested_dir = src_dir / "Materials";
        REQUIRE(fs::create_directories(nested_dir));

        Path          mat_file = nested_dir / "Hero.material";
        MaterialAsset mat{};
        mat.shader_id = "lyra:Standard";
        REQUIRE(ams.save_asset(mat, mat_file.string().c_str()).has_value());

        constexpr AssetID orig_guid = 0xCAFE000012345678ULL;
        {
            std::ofstream imp(mat_file.string() + ".import");
            imp << "{\"guid\": " << orig_guid << ", \"type\": \"MaterialAsset\"}\n";
        }
        ams.register_asset_entry(orig_guid, Path("app://PropsPack/Materials/Hero.material"), MaterialAsset::type);
        REQUIRE_EQ(ams.get_guid("app://PropsPack/Materials/Hero.material"), orig_guid);

        browser.navigate_to(assets, AssetBrowserDomain::App, true);
        REQUIRE(harness.step(1));
        browser.get_selection().select_only("PropsPack");
        REQUIRE(browser.action_duplicate_selected());

        Path copied_mat = assets / "PropsPack_Copy" / "Materials" / "Hero.material";
        Path copied_imp = Path(copied_mat.string() + ".import");
        REQUIRE(fs::exists(copied_mat));
        REQUIRE(fs::exists(copied_imp));

        AssetID copy_guid = ams.get_guid("app://PropsPack_Copy/Materials/Hero.material");
        CHECK_NE(copy_guid, 0ull);
        CHECK_NE(copy_guid, orig_guid);
        CHECK_EQ(ams.get_guid("app://PropsPack/Materials/Hero.material"), orig_guid);

        // 2. H7 regression: moving a directory updates descendant registry paths via AssetServer::move_directory_assets
        Path archive_dir = assets / "Archive";
        REQUIRE(fs::create_directories(archive_dir));
        REQUIRE(browser.move_asset_to_directory("app://PropsPack_Copy", archive_dir));

        CHECK_FALSE(fs::exists(assets / "PropsPack_Copy"));
        CHECK(fs::exists(archive_dir / "PropsPack_Copy" / "Materials" / "Hero.material"));
        CHECK_EQ(ams.get_guid("app://Archive/PropsPack_Copy/Materials/Hero.material"), copy_guid);
        CHECK_EQ(ams.get_path(copy_guid), "app://Archive/PropsPack_Copy/Materials/Hero.material");
    }

    // 3. H8 regression: focused AssetBrowser Ctrl+D duplicates ONLY the asset, NOT the selected scene entity
    {
        EditorTestHarness isolated(EditorTestConfig{.width = 800, .height = 600, .docking = false, .mount_editor = false});
        GUIDescriptor     gui_desc{};
        gui_desc.window    = isolated.window_handle();
        gui_desc.surface   = *isolated.context().services.get<GPUSurface*>();
        gui_desc.compiler  = *isolated.context().services.get<Compiler*>();
        gui_desc.docking   = false;
        gui_desc.viewports = false;
        gui_desc.width     = 800;
        gui_desc.height    = 600;
        gui_desc.layout_path.clear();

        UILayer                  ui_layer(gui_desc);
        EditorTruth              iso_truth;
        EditorClipboard          iso_clip;
        HierarchyView::Selection iso_sel;
        AssetBrowserView         iso_browser(isolated.project().get_assets_root(), isolated.project().get_engine_assets_root());
        Vector<String>           iso_cmds;

        isolated.app().get_services().add<EditorTruth*>(&iso_truth);
        isolated.app().get_services().add<EditorClipboard*>(&iso_clip);
        isolated.app().get_services().add<HierarchyView::Selection*>(&iso_sel);
        iso_truth.bind(isolated.context());
        isolated.app().bind(ui_layer);
        isolated.app().bind<AppEvent::UPDATE, &set_browser_panel_bounds>();
        isolated.app().bind(iso_browser);
        setup_editor_commands(isolated.context(), iso_cmds);
        isolated.app().bind<AppEvent::UPDATE, &dispatch_shortcuts_cb>();

        REQUIRE(isolated.step(2));
        REQUIRE(iso_browser.action_create_material("ShortcutTarget"));
        REQUIRE(iso_browser.select_asset_file(isolated.project().get_assets_root() / "ShortcutTarget.material"));

        Entity iso_ent = create_empty_entity(isolated.context());
        isolated.world().set_name(SceneNode(iso_ent), "IsoEntity");
        iso_sel.select_only(iso_ent);
        usize before_entity_count = isolated.world().registry.view<NodeName>().size();

        isolated.click_at(Vector2(380.0f, 10.0f));
        REQUIRE(isolated.step(2));
        isolated.move_mouse(Vector2(-10.0f, -10.0f));
        REQUIRE(isolated.step(2));
        isolated.press_chord(KeyButton::D, ModifierKey::CTRL);
        REQUIRE(isolated.step(2));

        // Asset was duplicated, scene entity was NOT duplicated
        CHECK(fs::exists(isolated.project().get_assets_root() / "ShortcutTarget_Copy.material"));
        CHECK_EQ(isolated.world().registry.view<NodeName>().size(), before_entity_count);

        // 3b. Esc while focused in AssetBrowser clears asset selection and does NOT deselect scene entity
        isolated.press_key(KeyButton::ESC);
        REQUIRE(isolated.step(2));
        CHECK_EQ(iso_sel.count(), 1u);
        CHECK(iso_browser.get_selection().empty());
        REQUIRE(iso_browser.select_asset_file(isolated.project().get_assets_root() / "ShortcutTarget.material"));

        // 4. 4.4 regression: Ctrl+X over focused AssetBrowser does NOT cut the selected scene entity
        isolated.press_chord(KeyButton::X, ModifierKey::CTRL);
        REQUIRE(isolated.step(2));
        CHECK_FALSE(iso_clip.has_data());
        CHECK(isolated.world().registry.valid(iso_ent));

        // 5. 4.4 regression: shortcuts over read-only Sys domain still do NOT leak into scene entity commands
        iso_browser.navigate_to(isolated.project().get_engine_assets_root(), AssetBrowserDomain::Sys, true);
        REQUIRE(isolated.step(2));
        isolated.press_chord(KeyButton::D, ModifierKey::CTRL);
        REQUIRE(isolated.step(2));
        CHECK_EQ(isolated.world().registry.view<NodeName>().size(), before_entity_count);
        isolated.press_chord(KeyButton::X, ModifierKey::CTRL);
        REQUIRE(isolated.step(2));
        CHECK_FALSE(iso_clip.has_data());
        isolated.press_key(KeyButton::DEL);
        REQUIRE(isolated.step(2));
        CHECK(isolated.world().registry.valid(iso_ent));

        for (auto key : {KeyButton::A, KeyButton::C}) {
            isolated.press_chord(key, ModifierKey::CTRL);
            REQUIRE(isolated.step(2));
            CHECK_FALSE(iso_clip.has_data());
            CHECK_EQ(iso_sel.count(), 1u);
            CHECK_EQ(isolated.world().registry.view<NodeName>().size(), before_entity_count);
        }

        // Pre-populate entity clipboard so Ctrl+V would genuinely paste an entity if it leaked!
        REQUIRE(copy_entity_action(isolated.context()));
        REQUIRE(iso_clip.has_data());
        isolated.press_chord(KeyButton::V, ModifierKey::CTRL);
        REQUIRE(isolated.step(2));
        CHECK_EQ(isolated.world().registry.view<NodeName>().size(), before_entity_count);
        iso_clip.clear();

        // F2 would open the global rename modal via render_editor_modals() if it leaked!
        isolated.press_key(KeyButton::F2);
        REQUIRE(isolated.step(2));
        CHECK_FALSE(ui::is_modal_active());

        // Esc in Sys domain also does not deselect scene entity
        isolated.press_key(KeyButton::ESC);
        REQUIRE(isolated.step(2));
        CHECK_EQ(iso_sel.count(), 1u);
        for (const auto& id : iso_cmds) {
            ui::command::unregister_command(id);
        }
        isolated.app().shutdown();
    }
}

TEST_CASE("editor::asset_server::directory_duplicate_preserves_import_settings_and_remaps_internal_refs")
{
    EditorTestHarness harness;
    REQUIRE(harness.step(3));

    auto& ams    = harness.asset_server();
    Path  assets = harness.project().get_assets_root();

    // Build a folder containing two assets where Main.material references Base.material by GUID
    Path src_dir = assets / "AssetBundle";
    REQUIRE(fs::create_directories(src_dir));

    constexpr AssetID base_guid = 0x7777000011110001ULL;
    constexpr AssetID main_guid = 0x7777000011110002ULL;

    Path          base_file = src_dir / "Base.material";
    MaterialAsset base_mat{};
    base_mat.shader_id = "lyra:Standard";
    REQUIRE(ams.save_asset(base_mat, base_file.string().c_str()).has_value());
    {
        std::ofstream imp(base_file.string() + ".import");
        imp << "{\n"
            << "  \"guid\": " << base_guid << ",\n"
            << "  \"type\": \"MaterialAsset\",\n"
            << "  \"custom_quality\": \"ultra\",\n"
            << "  \"srgb\": false\n"
            << "}\n";
    }
    ams.register_asset_entry(base_guid, Path("app://AssetBundle/Base.material"), MaterialAsset::type);

    Path main_file = src_dir / "Main.material";
    {
        std::ofstream mf(main_file);
        mf << "#usda 1.0\n"
           << "# Unrelated comment with " << base_guid << " must remain unchanged\n"
           << "def Material \"Material\"\n"
           << "{\n"
           << "    def Shader \"SurfaceShader\"\n"
           << "    {\n"
           << "        uniform token info:id = \"lyra:Standard\"\n"
           << "        custom string lyra:albedoMap = \"" << base_guid << "\"\n"
           << "    }\n"
           << "}\n";
    }
    {
        std::ofstream imp(main_file.string() + ".import");
        imp << "{\n"
            << "  \"guid\": " << main_guid << ",\n"
            << "  \"type\": \"MaterialAsset\",\n"
            << "  \"custom_preset\": \"hero_skin\",\n"
            << "  \"dependencies\": [" << base_guid << "]\n"
            << "}\n";
    }
    ams.register_asset_entry(main_guid, Path("app://AssetBundle/Main.material"), MaterialAsset::type);

    // Duplicate the whole bundle directory via AssetServer::duplicate_asset (R8, B3)
    Path dst_dir = assets / "AssetBundle_Copy";
    auto dup_res = ams.duplicate_asset(src_dir, dst_dir);
    REQUIRE(dup_res.has_value());

    AssetID base_copy_guid = ams.get_guid("app://AssetBundle_Copy/Base.material");
    AssetID main_copy_guid = ams.get_guid("app://AssetBundle_Copy/Main.material");
    CHECK_NE(base_copy_guid, 0ull);
    CHECK_NE(main_copy_guid, 0ull);
    CHECK_NE(base_copy_guid, base_guid);
    CHECK_NE(main_copy_guid, main_guid);

    // 1. Custom .import settings are preserved on copied assets
    {
        std::ifstream f((dst_dir / "Base.material.import"));
        REQUIRE(f.is_open());
        JSON j = JSON::parse(f);
        CHECK_EQ(j["guid"].get<AssetID>(), base_copy_guid);
        CHECK_EQ(j["custom_quality"].get<String>(), "ultra");
        CHECK_EQ(j["srgb"].get<bool>(), false);
    }
    {
        std::ifstream f((dst_dir / "Main.material.import"));
        REQUIRE(f.is_open());
        JSON j = JSON::parse(f);
        CHECK_EQ(j["guid"].get<AssetID>(), main_copy_guid);
        CHECK_EQ(j["custom_preset"].get<String>(), "hero_skin");
        REQUIRE(j.contains("dependencies"));
        REQUIRE_EQ(j["dependencies"].size(), 1u);
        CHECK_EQ(j["dependencies"][0].get<AssetID>(), base_copy_guid);
    }

    // 2. Typed GUID reference inside copied Main.material was rewritten, while comment stayed untouched (B3)
    {
        std::ifstream f(dst_dir / "Main.material");
        REQUIRE(f.is_open());
        String content((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK_NE(content.find("custom string lyra:albedoMap = \"" + std::to_string(base_copy_guid) + "\""), String::npos);
        CHECK_NE(content.find("# Unrelated comment with " + std::to_string(base_guid)), String::npos);
    }

    // 3. Originals remain completely untouched
    CHECK_EQ(ams.get_guid("app://AssetBundle/Base.material"), base_guid);
    CHECK_EQ(ams.get_guid("app://AssetBundle/Main.material"), main_guid);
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
    shared_mat.shader_id        = "lyra:TestSelected";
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
        sp.name                                  = "UnrelatedCube";
        sp.position                              = Vector3(static_cast<float>(i), 0.0f, -10.0f);
        auto node                                = harness.scene_manager().spawn_cube(sp);
        world.get_component<Mesh>(node).material = MaterialAssetHandle(other_mat_guid);
        world.registry.patch<Mesh>(node.entity, [](Mesh&) {
        });
        unrelated.push_back(node.entity);
    }

    Vector<Entity> dependents;
    for (int i = 0; i < 3; ++i) {
        SpawnParams sp{};
        sp.name                                  = "SharedTexCube";
        sp.position                              = Vector3(static_cast<float>(i), 2.0f, 0.0f);
        auto node                                = harness.scene_manager().spawn_cube(sp);
        world.get_component<Mesh>(node).material = MaterialAssetHandle(shared_mat_guid);
        world.registry.patch<Mesh>(node.entity, [](Mesh&) {
        });
        dependents.push_back(node.entity);
    }

    REQUIRE(harness.step(3));

    // S5 regression: invalidating shared_tex_guid scans ONLY the 3 dependent meshes (never the 50 unrelated ones)
    render_world->invalidate_texture(shared_tex_guid);
    CHECK_EQ(render_world->get_last_invalidation_scanned_meshes(), 3u);

    REQUIRE(harness.step(2));
    render_world->invalidate_material_shader(shared_mat.shader_id);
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
