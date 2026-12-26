#include <fstream>
#include <doctest/doctest.h>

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
