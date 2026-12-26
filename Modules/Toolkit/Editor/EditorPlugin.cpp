#include "EditorApp.h"
#include "../AppOptions.h"

using namespace lyra;

static bool configure(AppLaunch& launch, int argc, const char* argv[], int& exit_code)
{
    // clang-format off
    cxxopts::Options options("Lyra::Editor", "Lyra engine editor program.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<Path>())
        ("gfxapi", "graphics API backend (vulkan, d3d12, metal)", cxxopts::value<String>())
        ("renderer", "renderer backend (forward, deferred, pathtracer)", cxxopts::value<String>())
        ("h,help", "print usage")
    ;
    // clang-format on

    // parse arguments
    auto args = options.parse(argc, argv);
    if (!configure_project(launch, options, args, exit_code)) return false;
    auto&       config         = launch.config;
    const auto& manifest       = launch.manifest;
    config.title               = "Lyra Engine :: Editor";
    config.window_width        = 1920;
    config.window_height       = 1080;
    config.maximized           = true;
    config.graphics_debug      = true;
    config.graphics_validation = true;
    config.watch_assets        = true;
    config.create_missing_dirs = true;
    config.simulation_state    = SimulationState::EDIT;

    if (manifest.rhi_backend) config.rhi_backend = *manifest.rhi_backend;
    if (manifest.renderer_backend) config.renderer_backend = *manifest.renderer_backend;
    if (!manifest.name.empty()) config.title += " — " + manifest.name;
    if (args.count("gfxapi")) {
        config.rhi_backend = parse_rhi_backend(args["gfxapi"].as<String>());
    }
    if (args.count("renderer")) {
        config.renderer_backend = parse_renderer_backend(args["renderer"].as<String>());
    }
    return true;
}

static bool create_app(AppHandle& out, Project& project, Application& app, const AppLaunch&)
{
    auto desc        = app_ui_descriptor(app);
    desc.docking     = true;
    desc.layout_path = project.get_caches_root() / "imgui.ini";

    auto state  = new EditorApp(desc, project);
    out.pointer = state;
    state->bind(app);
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
            return "Editor";
        },
        .configure  = configure,
        .create_app = create_app,
        .delete_app = [](AppHandle handle) {
            delete handle.as_type<EditorApp>();
        },
    };
}
