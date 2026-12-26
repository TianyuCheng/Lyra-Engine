#include "../AppOptions.h"

#include <Lyra/Runtime.hpp>
#include <Lyra/FileSystem.hpp>

#include "Renderer.h"

using namespace lyra;

static Path resolve_startup_scene(const Path& assets_root, const String& requested_scene)
{
    if (!requested_scene.empty()) {
        // Virtual path (e.g. app://Scenes/Main.scene)
        if (requested_scene.find("://") != String::npos) {
            return Path(requested_scene);
        }

        Path candidate(requested_scene);
        if (candidate.is_absolute()) {
            std::error_code ec;
            Path            rel = fs::relative(candidate, assets_root, ec);
            if (!ec && !rel.empty() && *rel.begin() != "..") {
                return Path(VFSPath(vfs::SchemeApp, rel.generic_string()).to_string());
            }
            return candidate;
        }

        return Path(VFSPath(vfs::SchemeApp, candidate.generic_string()).to_string());
    }

    // Auto-discover the first .scene file under <project>/Assets/
    if (fs::exists(assets_root) && fs::is_directory(assets_root)) {
        Vector<Path>    found;
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(assets_root, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            if (entry.path().extension() == ".scene") {
                found.push_back(entry.path());
            }
        }
        if (!found.empty()) {
            std::sort(found.begin(), found.end());
            Path rel = fs::relative(found.front(), assets_root, ec);
            if (!ec && !rel.empty()) {
                return Path(VFSPath(vfs::SchemeApp, rel.generic_string()).to_string());
            }
        }
    }

    return {};
}

static bool configure(AppLaunch& launch, int argc, const char* argv[], int& exit_code)
{
    // clang-format off
    cxxopts::Options options("Lyra::Player", "Lyra engine standalone player.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<Path>())
        ("s,scene", "startup scene path (e.g. app://Scenes/Main.scene or relative to Assets/)", cxxopts::value<String>()->default_value(""))
        ("gfxapi", "graphics API backend (vulkan, d3d12, metal)", cxxopts::value<String>())
        ("renderer", "renderer backend (forward, deferred, pathtracer)", cxxopts::value<String>())
        ("width", "window width", cxxopts::value<uint>()->default_value("1280"))
        ("height", "window height", cxxopts::value<uint>()->default_value("720"))
        ("fullscreen", "start window in fullscreen mode")
        ("h,help", "print usage")
    ;
    // clang-format on

    auto args = options.parse(argc, argv);
    if (!configure_project(launch, options, args, exit_code)) return false;
    auto&       config         = launch.config;
    const auto& manifest       = launch.manifest;
    config.title               = "Lyra Engine :: Player";
    config.window_width        = 1280;
    config.window_height       = 720;
    config.fullscreen          = false;
    config.graphics_debug      = false;
    config.graphics_validation = false;
    config.watch_assets        = false;
    config.create_missing_dirs = false;
    config.simulation_state    = SimulationState::PLAY;

    config.apply_manifest(manifest);
    if (!manifest.name.empty()) config.title = manifest.name;
    launch.startup_scene = manifest.startup_scene;
    if (args.count("gfxapi")) {
        config.rhi_backend = parse_rhi_backend(args["gfxapi"].as<String>());
    }
    if (args.count("renderer")) {
        config.renderer_backend = parse_renderer_backend(args["renderer"].as<String>());
    }
    if (args.count("width")) {
        config.window_width = args["width"].as<uint>();
    }
    if (args.count("height")) {
        config.window_height = args["height"].as<uint>();
    }
    if (args.count("fullscreen")) {
        config.fullscreen = true;
    }
    if (args.count("scene")) {
        launch.startup_scene = args["scene"].as<String>();
    }
    return true;
}

struct PlayerApp
{
    UILayer        ui_layer;
    PlayerRenderer renderer;
};

static bool create_app(AppHandle& out, Project& project, Application& app, const AppLaunch& launch)
{
    auto state                    = new PlayerApp{UILayer(app_ui_descriptor(app)), {}};
    out.pointer                   = state;
    state->renderer.backend       = launch.config.renderer_backend;
    state->renderer.startup_scene = resolve_startup_scene(project.get_assets_root(), launch.startup_scene.string());
    app.bind(state->ui_layer);
    app.bind(state->renderer);
    return true;
}

LYRA_EXPORT void prepare()
{
}

LYRA_EXPORT void cleanup()
{
}

LYRA_EXPORT AppAPI create()
{
    return {
        .get_name = []() -> CString {
            return "Player";
        },
        .configure  = configure,
        .create_app = create_app,
        .delete_app = [](AppHandle handle) {
            delete handle.as_type<PlayerApp>();
        },
    };
}
