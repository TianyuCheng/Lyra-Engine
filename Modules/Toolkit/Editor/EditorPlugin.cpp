#include "../AppOptions.h"

#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>

// local editor ui headers
#include "Panels/SceneView.h"
#include "Panels/ConsoleView.h"
#include "Panels/HierarchyView.h"
#include "Panels/InspectorView.h"
#include "Panels/AssetBrowserView.h"

// other common headers
#include "Common/EditorLayout.h"
#include "Common/EditorMenuBar.h"
#include "Common/EditorCommands.h"

// local renderer
#include "Renderer.h"

using namespace lyra;

static void editor_update(AppContext& context)
{
    render_editor_menubar(context);

    // global shortcuts and command palette modal
    ui::command::dispatch_shortcuts();
    ui::command::palette();
    render_editor_modals(context);
}

static void editor_render(AppContext& context)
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

    // unified frame graph execution (scene + imgui; swapchain wait/signal attached to graph batches)
    renderer->render(backbuffer, context, command);

    // command buffer submission
    command.submit();

    // swapchain presentation
    backbuffer.present();
}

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

struct EditorApp
{
    UILayer          ui_layer;
    EditorLayout     layout{EditorLayoutDescriptor{.layout = {.bottom = 0.35f}}};
    ConsoleView      console{4096};
    AssetBrowserView files;
    InspectorView    inspector;
    HierarchyView    hierarchy;
    SceneView        scene;
    EditorRenderer   renderer;
    Vector<String>   commands;

    EditorApp(const GUIDescriptor& desc, Project& project)
        : ui_layer(desc), files(project.get_assets_root(), project.get_engine_assets_root()) {}

    ~EditorApp()
    {
        for (const auto& id : commands)
            ui::command::unregister_command(id);
    }
};

static bool create_app(AppHandle& out, Project& project, Application& app, const AppLaunch&)
{
    auto desc        = app_ui_descriptor(app);
    desc.docking     = true;
    desc.layout_path = project.get_caches_root() / "imgui.ini";

    auto state  = new EditorApp(desc, project);
    out.pointer = state;

    app.bind(state->ui_layer);
    app.bind(state->layout);
    app.bind(state->console);
    app.bind(state->files);
    app.bind(state->inspector);
    app.bind(state->hierarchy);
    app.bind(state->scene);
    app.bind(state->renderer);
    setup_editor_commands(app.get_context(), state->commands);
    app.bind<AppEvent::UPDATE, &editor_update>();
    app.bind<AppEvent::RENDER, &editor_render>();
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
