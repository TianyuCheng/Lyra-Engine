#include "EditorApp.h"
#include "Common/EditorMenuBar.h"
#include "Common/EditorCommands.h"

using namespace lyra;

EditorApp::EditorApp(const GUIDescriptor& desc, Project& project)
    : ui_layer(desc),
      session(project.get_caches_root()),
      layout(
          EditorLayoutDescriptor{.layout = EditorLayout::preset_layout(EditorLayoutPreset::DEFAULT)},
          project.get_caches_root().empty() ? Path{} : (project.get_caches_root() / "editor_layout.json")),
      files(project.get_assets_root(), project.get_engine_assets_root()),
      inspector(session.documents, session.edits),
      environment(project.get_root()),
      hierarchy(session.selection)
{
}

EditorApp::~EditorApp()
{
    if (bound_window) {
        bound_window->clear_on_close_requested();
        bound_window = nullptr;
    }
    bound_context = nullptr;

    reset_editor_modals();
}

void EditorApp::bind(Application& app)
{
    bound_context = &app.get_context();

    app.get_services().add<EditorPanelVisibility*>(&panel_visibility);

    if (auto window = app.get_services().try_get<Window*>()) {
        bound_window = window;
        window->set_on_close_requested(WindowCloseRequestedCallback::create<EditorApp, &EditorApp::on_close_requested>(*this));
    }

    app.bind(ui_layer);
    app.bind(layout);
    session.bind(app);
    app.bind(files);
    app.bind(console);
    app.bind(inspector);
    app.bind(environment);
    app.bind(hierarchy);
    app.bind(scene);
    app.bind(renderer);
    setup_editor_commands(app.get_context(), session.commands);
    app.bind<AppEvent::UPDATE, &EditorApp::update>(*this);
    app.bind<AppEvent::RENDER, &EditorApp::render>(*this);
    app.bind<AppEvent::DESTROY, &EditorApp::destroy>(*this);
}

void EditorApp::destroy(AppContext&)
{
    bound_context = nullptr;
    if (bound_window) {
        bound_window->clear_on_close_requested();
        bound_window = nullptr;
    }
}

bool EditorApp::on_close_requested()
{
    if (closing) return true;
    if (checking_close) return false;
    struct CloseGuard
    {
        bool& flag;
        ~CloseGuard() { flag = false; }
    };
    checking_close = true;
    CloseGuard guard{checking_close};
    closing = confirm_close();
    return closing;
}

bool EditorApp::confirm_close()
{
    if (!bound_context) return true;
    auto&      context     = *bound_context;
    auto       scene       = context.services.try_get<SceneManager*>();
    const bool scene_dirty = session.play_session.has_snapshot() ? session.play_session.get_snapshot().was_dirty : scene && scene->is_dirty();
    const auto assets      = inspector.dirty_asset_count();
    if (!scene_dirty && !assets) return true;

    String changes = scene_dirty ? "The authored scene" : "";
    if (assets) {
        if (scene_dirty) changes += " and ";
        changes += std::to_string(assets) + " asset document(s)";
    }
    if (ui::dialog::confirm("Unsaved Changes", changes + " contain unsaved changes. Save before closing? Choose No to discard or cancel.")) {
        if (scene_dirty) {
            ensure_simulation_stopped(context);
            if (!scene || !ui::command::execute("scene.save") || scene->is_dirty()) return false;
        }
        if (assets && !inspector.save_all_dirty_assets(context)) {
            ui::dialog::alert("Save failed", "Some asset edits could not be saved. The editor will remain open.", ui::StatusRole::Error);
            return false;
        }
        return true;
    }
    if (!ui::dialog::confirm("Discard changes?", "Discard unsaved changes and close? Choose No to continue editing.")) return false;
    if (assets) inspector.discard_all_dirty_assets(context);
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
