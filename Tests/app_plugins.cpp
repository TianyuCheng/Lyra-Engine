#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <fstream>
#include <doctest/doctest.h>
#include "../Tools/CLI/AppHost.h"
#include <absl/cleanup/cleanup.h>
#include <Lyra/Windowing/WSIMock.h>
#include <Lyra/UISystem/Widgets/UI.h>
#include <Lyra/Scripting/ScriptRegistry.h>
#include <Lyra/UISystem/Renderer/GUITypes.h>
#include <Lyra/UISystem/Widgets/UICommand.h>

using namespace lyra;

static uint   frames;
static uint   releases;
static uint   shutdowns;
static AppAPI original;
static bool   native_close;

static void count_shutdown(AppContext&)
{
    ++shutdowns;
}

static void draw_overlay(AppContext&)
{
    if (frames > 0) ui::panel("Test overlay", [] {
    });
}

static void count_frame(AppContext& context)
{
    auto gui = context.services.get<GUIRenderer*>();
    if (frames == 0 && !ui::command::get_command("scene.new")) CHECK_FALSE(gui->has_draw_data());
    if (frames == 2) CHECK(gui->has_draw_data());
    ++frames;
    if (native_close && frames == 3) {
        auto window = context.services.get<Window*>();
        window->close();
        window->close(); // duplicate deferred requests must tear down exactly once
    }
}

static void exercise_app(const Path& root, CString name, bool fail = false)
{
    AppPlugin     plugin;
    auto          token      = ScriptRegistry::next_token();
    absl::Cleanup unregister = [token] {
        ScriptRegistry::unregister(token);
    };
    {
        ScriptRegistry::Scope scope(token);
        REQUIRE(plugin.load((Path(LYRA_APP_DIR) / name).string()).has_value());
    }
    original          = *plugin.get_api();
    const bool editor = StringView(name) == "lyra-editor";
    REQUIRE(StringView(original.get_name()) == (editor ? "Editor" : "Player"));
    fs::create_directories(root / "Assets");
    fs::create_directories(root / "Caches");
    std::ofstream(root / "Project.toml") << "[window]\nwidth = 400\nheight = 240\n";
    AppLaunch launch;
    launch.config.root = root;
    int         code   = -1;
    const char* args[] = {"lyra", "--width", "320", nullptr};
    REQUIRE(original.configure(launch, editor ? 1 : 3, args, code));
    if (!editor) {
        CHECK(launch.config.window_width == 320);
        CHECK(launch.config.window_height == 240);
    }

    mockwindow::reset();
    mockwindow::set_max_frames(3);
    launch.config.window_backend = native_close ? WindowBackend::GLFW : WindowBackend::MOCK;
    launch.config.rhi_backend    = RHIBackend::MOCKGPU;
    launch.config.window_width   = 640;
    launch.config.window_height  = 480;
    frames = releases = shutdowns = 0;
    auto api                      = original;
    api.create_app                = [](AppHandle& out, Project& project, Application& app, const AppLaunch& options) {
        app.bind<AppEvent::DESTROY, &count_shutdown>();
        app.bind<AppEvent::UPDATE, &draw_overlay>();
        app.bind<AppEvent::RENDER_POST, &count_frame>();
        return original.create_app(out, project, app, options);
    };
    if (fail) {
        api.create_app = [](AppHandle& out, Project& project, Application& app, const AppLaunch& options) {
            app.bind<AppEvent::DESTROY, &count_shutdown>();
            original.create_app(out, project, app, options);
            return false;
        };
    }
    api.delete_app = [](AppHandle instance) {
        CHECK(shutdowns == 1);
        ++releases;
        original.delete_app(instance);
    };
    CHECK(run_configured_app(api, std::move(launch)) == (fail ? EXIT_FAILURE : EXIT_SUCCESS));
    CHECK(frames == (fail ? 0 : 3));
    CHECK(releases == 1);
    CHECK(shutdowns == 1);
    CHECK(ui::command::get_command("scene.new") == nullptr);
    if (editor && !fail) CHECK(fs::file_size(root / "Caches/imgui.ini") > 0);
    original = {};
}

TEST_CASE("app plugins release callbacks and support sequential launches")
{
    auto          root    = fs::temp_directory_path() / ("lyra-app-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    absl::Cleanup cleanup = [&] {
        std::error_code ec;
        fs::remove_all(root, ec);
    };
    const char* help[] = {"lyra", "--help", nullptr};
    const char* bad[]  = {"lyra", "--unknown", nullptr};
    auto        player = Path(LYRA_APP_DIR) / "lyra-player";
    CHECK(run_app_plugin(player, root, 2, help) == EXIT_SUCCESS);
    CHECK(run_app_plugin(player, root, 2, bad) == EXIT_FAILURE);
    CHECK(run_app_plugin(player, root, 1, help) == EXIT_FAILURE);
    CHECK(run_app_plugin(root / "missing", root, 1, help) == EXIT_FAILURE);
    fs::create_directories(root);
    std::ofstream(root / "Project.toml") << "[invalid";
    CHECK(run_app_plugin(player, root, 1, help) == EXIT_FAILURE);
    exercise_app(root / "A", "lyra-editor");
    exercise_app(root / "B", "lyra-editor");
    exercise_app(root / "A", "lyra-editor");
    exercise_app(root / "C", "lyra-player", true);
    exercise_app(root / "C", "lyra-player");
}

// Opt-in because this opens native windows and requires a desktop session.
TEST_CASE("editor GLFW close releases callbacks once per launch" * doctest::skip(!std::getenv("LYRA_TEST_GLFW_CLOSE")))
{
    auto root             = fs::temp_directory_path() / ("lyra-glfw-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    native_close          = true;
    absl::Cleanup cleanup = [&] {
        native_close = false;
        std::error_code ec;
        fs::remove_all(root, ec);
    };
    for (int i = 0; i < 3; ++i)
        exercise_app(root, "lyra-editor");
}
