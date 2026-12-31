#include "EditorApp.h"
#include "Common/EditorMenuBar.h"
#include "Common/EditorCommands.h"

using namespace lyra;

EditorApp::EditorApp(const GUIDescriptor& desc, Project& project)
    : ui_layer(desc), files(project.get_assets_root(), project.get_engine_assets_root())
{
}

EditorApp::~EditorApp()
{
    for (const auto& id : commands) {
        ui::command::unregister_command(id);
    }
    reset_editor_modals();
}

void EditorApp::bind(Application& app)
{
    app.get_services().add<EditorTruth*>(&truth);
    truth.bind(app.get_context());

    app.bind(ui_layer);
    app.bind(layout);
    app.bind(console);
    app.bind(files);
    app.bind(inspector);
    app.bind(hierarchy);
    app.bind(scene);
    app.bind(renderer);
    setup_editor_commands(app.get_context(), commands);
    app.bind<AppEvent::UPDATE, &EditorApp::update>(*this);
    app.bind<AppEvent::RENDER, &EditorApp::render>(*this);
}

void EditorApp::update(AppContext& context)
{
    render_editor_menubar(context);

    // global shortcuts and command palette modal
    ui::command::dispatch_shortcuts();
    ui::command::palette();
    render_editor_modals(context);
}

void EditorApp::render(AppContext& context)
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
