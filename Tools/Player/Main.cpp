#include <algorithm>
#include <cxxopts.hpp>

#include <Lyra/Lyra.hpp>
#include <Lyra/Runtime/Project.h>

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

int main(int argc, const char* argv[])
{
    const char* default_gfxapi =
#if defined(__APPLE__)
        "metal";
#elif defined(_WIN32)
        "d3d12";
#else
        "vulkan";
#endif

    // clang-format off
    cxxopts::Options options("Lyra::Player", "Lyra engine standalone player.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<std::filesystem::path>())
        ("s,scene", "startup scene path (e.g. app://Scenes/Main.scene or relative to Assets/)", cxxopts::value<std::string>()->default_value(""))
        ("gfxapi", "graphics API backend (vulkan, d3d12, metal)", cxxopts::value<std::string>()->default_value(default_gfxapi))
        ("renderer", "renderer backend (forward, deferred, pathtracer)", cxxopts::value<std::string>()->default_value("forward"))
        ("width", "window width", cxxopts::value<uint>()->default_value("1280"))
        ("height", "window height", cxxopts::value<uint>()->default_value("720"))
        ("fullscreen", "start window in fullscreen mode")
        ("h,help", "print usage")
    ;
    // clang-format on

    auto args = options.parse(argc, argv);
    if (args.count("help")) {
        spdlog::info("{}", options.help());
        return EXIT_SUCCESS;
    }

    Path project_root = args.count("project") ? args["project"].as<Path>() : fs::current_path();
    if (Project::find_manifest(project_root).empty()) {
        spdlog::error("Missing Project.toml (or project.toml) in '{}'. Pass -p <project_dir> or run from a Lyra project root.", project_root.string());
        return EXIT_FAILURE;
    }

    ProjectConfig config;
    config.root                = project_root;
    config.title               = "Lyra Engine :: Player";
    config.window_width        = 1280;
    config.window_height       = 720;
    config.fullscreen          = false;
    config.graphics_debug      = false;
    config.graphics_validation = false;
    config.watch_assets        = false;
    config.create_missing_dirs = false;
    config.simulation_state    = SimulationState::PLAY;
    config.argv0               = argc > 0 ? argv[0] : nullptr;

    // project runtime host (declared before Application so plugins outlive ScriptLayer)
    Project project(config);
    if (!fs::exists(project.get_root())) {
        spdlog::error("[Player] Project directory does not exist: {}", project.get_root().string());
        return EXIT_FAILURE;
    }

    // precedence: CLI flags > Project.toml > defaults
    String requested_scene;
    if (project.has_manifest()) {
        project.apply_manifest(project.get_manifest());
        config = project.get_config();
        if (!project.get_manifest().name.empty()) {
            config.title = project.get_manifest().name;
        }
        if (!project.get_manifest().startup_scene.empty()) {
            requested_scene = project.get_manifest().startup_scene.string();
        }
    }
    if (args.count("gfxapi")) {
        config.rhi_backend = parse_rhi_backend(args["gfxapi"].as<std::string>());
    }
    if (args.count("renderer")) {
        config.renderer_backend = parse_renderer_backend(args["renderer"].as<std::string>());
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
        requested_scene = args["scene"].as<std::string>();
    }
    project.set_config(config);

    project.load_plugins();

    auto app = project.create_application();
    project.bind_layers(*app);

    // ui layer (for optional debug overlays / toggles)
    auto uilayer = lyra::execute([&]() {
        auto desc      = GUIDescriptor{};
        desc.window    = *app->get_services().get<Window*>();
        desc.surface   = *app->get_services().get<GPUSurface*>();
        desc.compiler  = *app->get_services().get<Compiler*>();
        desc.docking   = false;
        desc.viewports = false;

        auto layer = std::make_unique<UILayer>(desc);
        layer->apply_context();
        app->bind(*layer);
        return std::move(layer);
    });

    PlayerRenderer player_renderer;
    player_renderer.backend       = config.renderer_backend;
    player_renderer.startup_scene = resolve_startup_scene(project.get_assets_root(), requested_scene);
    app->bind(player_renderer);

    app->run();
    return EXIT_SUCCESS;
}
