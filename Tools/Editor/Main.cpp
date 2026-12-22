#include <cxxopts.hpp>

// uber header for lyra engine
#include <Lyra/Lyra.hpp>
#include <Lyra/Runtime/Project.h>

// local editor ui headers
#include "Panels/AssetBrowserView.h"
#include "Panels/ConsoleView.h"
#include "Panels/HierarchyView.h"
#include "Panels/InspectorView.h"
#include "Panels/SceneView.h"

// other common headers
#include "Common/EditorLayout.h"
#include "Common/EditorMenuBar.h"
#include "Common/EditorCommands.h"

// local renderer
#include "Renderer.h"

using namespace lyra;

static void imgui_update(AppContext& context)
{
    lyra::execute_once([&context]() {
        setup_editor_commands(context);
    });

    render_editor_menubar(context);

    // global shortcuts and command palette modal
    ui::command::dispatch_shortcuts();
    ui::command::palette();
    render_editor_modals(context);
}

static void imgui_render(AppContext& context)
{
    auto device   = context.services.get<GPUDevice*>();
    auto surface  = context.services.get<GPUSurface*>();
    auto renderer = context.services.get<EditorRenderer*>();

    // command buffer
    auto command = lyra::execute([&]() {
        auto desc  = GPUCommandBufferDescriptor{};
        desc.queue = GPUQueueType::DEFAULT;
        return device->create_command_buffer(desc);
    });

    // current backbuffer
    auto backbuffer = surface->get_current_texture();
    if (!backbuffer.texture.valid() || !backbuffer.view.valid()) {
        command.submit();
        return;
    }

    // synchronization
    command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
    command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);

    // unified frame graph execution (scene + imgui)
    renderer->render(backbuffer, context, command);

    // command buffer submission
    command.submit();

    // swapchain presentation
    backbuffer.present();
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
    cxxopts::Options options("Lyra::Editor", "Lyra engine editor program.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<std::filesystem::path>())
        ("gfxapi", "graphics API backend (vulkan, d3d12, metal)", cxxopts::value<std::string>()->default_value(default_gfxapi))
        ("renderer", "renderer backend (forward, deferred, pathtracer)", cxxopts::value<std::string>()->default_value("forward"))
        ("h,help", "print usage")
    ;
    // clang-format on

    // parse arguments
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

    // project runtime host (declared before Application so plugins outlive ScriptLayer)
    ProjectConfig project_config;
    project_config.root                = project_root;
    project_config.title               = "Lyra Engine :: Editor";
    project_config.window_width        = 1920;
    project_config.window_height       = 1080;
    project_config.maximized           = true;
    project_config.graphics_debug      = true;
    project_config.graphics_validation = true;
    project_config.watch_assets        = true;
    project_config.create_missing_dirs = true;
    project_config.simulation_state    = SimulationState::EDIT;
    project_config.argv0               = argc > 0 ? argv[0] : nullptr;

    Project project(project_config);

    // precedence: CLI flags > Project.toml > defaults
    if (project.has_manifest()) {
        const auto& m = project.get_manifest();
        if (m.rhi_backend) project_config.rhi_backend = *m.rhi_backend;
        if (m.renderer_backend) project_config.renderer_backend = *m.renderer_backend;
        if (!m.name.empty()) project_config.title = "Lyra Engine :: Editor — " + m.name;
    }
    if (args.count("gfxapi")) {
        project_config.rhi_backend = parse_rhi_backend(args["gfxapi"].as<std::string>());
    }
    if (args.count("renderer")) {
        project_config.renderer_backend = parse_renderer_backend(args["renderer"].as<std::string>());
    }
    project.set_config(project_config);

    // load project script plugin modules (auto-registers ScriptAPI via lyra-bindgen)
    project.load_plugins();

    // application
    auto app = project.create_application();

    // core engine layers (Asset, Timing, Input, Render, Scene, Script)
    project.bind_layers(*app);

    const auto& assets_root        = project.get_assets_root();
    const auto& caches_root        = project.get_caches_root();
    const auto& engine_assets_root = project.get_engine_assets_root();

    // ui layer
    auto uilayer = lyra::execute([&]() {
        auto desc      = GUIDescriptor{};
        desc.window    = *app->get_services().get<Window*>();
        desc.surface   = *app->get_services().get<GPUSurface*>();
        desc.compiler  = *app->get_services().get<Compiler*>();
        desc.docking   = true;
        desc.viewports = false;

        auto layer = std::make_unique<UILayer>(desc);
        layer->apply_context(); // inlined into executable, sets GImGui in lyra-editor.exe

        // Store per-project ImGui layout under <project>/Caches/imgui.ini to keep project roots clean
        static std::string imgui_ini_path = (caches_root / "imgui.ini").string();
        ImGui::GetIO().IniFilename        = imgui_ini_path.c_str();
        if (fs::exists(caches_root / "imgui.ini")) {
            ImGui::LoadIniSettingsFromDisk(imgui_ini_path.c_str());
        }

        app->bind(*layer);
        return std::move(layer);
    });

    // layout layer
    auto layout = lyra::execute([&]() {
        auto desc          = EditorLayoutDescriptor{};
        desc.layout.left   = 0.20f;
        desc.layout.right  = 0.25f;
        desc.layout.bottom = 0.35f;

        auto layer = std::make_unique<EditorLayout>(desc);
        app->bind(*layer);
        return std::move(layer);
    });

    // editor components (console logs)
    auto console = std::make_unique<ConsoleView>(4096);
    app->bind<ConsoleView>(*console);

    // editor components (asset browser)
    auto files = std::make_unique<AssetBrowserView>(assets_root, engine_assets_root);
    app->bind<AssetBrowserView>(*files);

    // editor components (object inspector)
    auto inspector = std::make_unique<InspectorView>();
    app->bind<InspectorView>(*inspector);

    // editor components (scene tree hierarchy)
    auto hierarchy = std::make_unique<HierarchyView>();
    app->bind<HierarchyView>(*hierarchy);

    // editor components (scene)
    auto sceneview = std::make_unique<SceneView>();
    app->bind<SceneView>(*sceneview);

    // editor viewport renderer
    auto renderer = std::make_unique<EditorRenderer>();
    app->bind<EditorRenderer>(*renderer);

    // bind additional systems
    app->bind<AppEvent::UPDATE, &imgui_update>();
    app->bind<AppEvent::RENDER, &imgui_render>();

    // event loop
    app->run();
    return EXIT_SUCCESS;
}
