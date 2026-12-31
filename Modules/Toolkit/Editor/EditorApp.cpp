#include "EditorApp.h"
#include "Common/EditorMenuBar.h"
#include "Common/EditorCommands.h"

using namespace lyra;

EditorApp::EditorApp(const GUIDescriptor& desc, Project& project)
    : ui_layer(desc),
      recent_scenes(project.get_caches_root().empty() ? Path{} : (project.get_caches_root() / "recent_scenes.json")),
      layout(
          EditorLayoutDescriptor{.layout = EditorLayout::preset_layout(EditorLayoutPreset::DEFAULT)},
          project.get_caches_root().empty() ? Path{} : (project.get_caches_root() / "editor_layout.json")),
      files(project.get_assets_root(), project.get_engine_assets_root()),
      environment(project.get_root())
{
}

EditorApp::~EditorApp()
{
    if (bound_window) {
        bound_window->clear_on_close_requested();
        bound_window = nullptr;
    }
    bound_context = nullptr;

    for (const auto& id : commands) {
        ui::command::unregister_command(id);
    }
    reset_editor_modals();
}

void EditorApp::bind(Application& app)
{
    bound_context = &app.get_context();

    app.get_services().add<EditorTruth*>(&truth);
    app.get_services().add<EditorPanelVisibility*>(&panel_visibility);
    app.get_services().add<EditorRecentScenes*>(&recent_scenes);
    app.get_services().add<EditorClipboard*>(&clipboard);

    truth.bind(app.get_context());
    recent_scenes.bind(app.get_context());

    if (auto window = app.get_services().try_get<Window*>()) {
        bound_window = window;
        window->set_on_close_requested(WindowCloseRequestedCallback::create<EditorApp, &EditorApp::on_close_requested>(*this));
    }

    app.bind(ui_layer);
    app.bind(layout);
    play_session.bind(app);
    app.bind(files);
    app.bind(console);
    app.bind(inspector);
    app.bind(environment);
    app.bind(hierarchy);
    app.bind(scene);
    app.bind(renderer);
    setup_editor_commands(app.get_context(), commands);
    app.bind<AppEvent::UPDATE, &EditorApp::update>(*this);
    app.bind<AppEvent::RENDER, &EditorApp::render>(*this);
    app.bind<AppEvent::DESTROY, &EditorApp::destroy>(*this);
}

void EditorApp::destroy(AppContext&)
{
    if (bound_window) {
        bound_window->clear_on_close_requested();
        bound_window = nullptr;
    }
}

bool EditorApp::on_close_requested()
{
    if (!bound_context) {
        return true;
    }

    auto  scene_mgr       = bound_context->services.try_get<SceneManager*>();
    bool  scene_dirty     = scene_mgr && scene_mgr->is_dirty();
    usize dirty_assets    = inspector.dirty_asset_count();
    bool  assets_dirty    = dirty_assets > 0;

    if (scene_dirty || assets_dirty) {
        String msg;
        if (scene_dirty && assets_dirty) {
            msg = "The active scene and " + std::to_string(dirty_assets) + " modified asset(s) have unsaved changes. Discard all changes and close the editor?";
        } else if (scene_dirty) {
            msg = "The active scene has unsaved changes. Discard changes and close the editor?";
        } else {
            msg = std::to_string(dirty_assets) + " modified asset(s) have unsaved changes. Discard changes and close the editor?";
        }

        if (!ui::dialog::confirm("Unsaved Changes", msg)) {
            return false;
        }
        if (assets_dirty) {
            inspector.discard_all_dirty_assets(*bound_context);
        }
    }
    return true;
}

void EditorApp::update(AppContext& context)
{
    render_editor_menubar(context);

    // global shortcuts and command palette modal
    ui::command::dispatch_shortcuts();
    if (!ui::is_text_input_active() && !ui::is_modal_active() && !ui::command::is_palette_open()) {
        if (ui::is_key_down(KeyButton::CTRL) && !ui::is_key_down(KeyButton::SHIFT) && !ui::is_key_down(KeyButton::ALT) && ui::is_key_pressed(KeyButton::Y)) {
            ui::command::execute("edit.redo");
        }
    }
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
