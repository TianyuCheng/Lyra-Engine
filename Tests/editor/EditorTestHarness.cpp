#include <chrono>
#include <fstream>
#include <Lyra/Utilities/Sync.h>

#include "EditorTestHarness.h"
#include "Common/EditorCommands.h"

using namespace lyra;
using namespace lyra::testing;

static Path create_temp_project_root()
{
    static Atomic<ulong> counter{0};
    auto                 stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    Path                 root  = fs::temp_directory_path() /
                                 ("lyra_editor_test_" + std::to_string(stamp) + "_" + std::to_string(counter.fetch_add(1)));

    fs::create_directories(root / "Assets");
    fs::create_directories(root / "Caches");
    std::ofstream(root / "Project.toml") << "[project]\nname = \"EditorTestProject\"\n";
    return root;
}

ui::dialog::DialogHandler MockDialogController::make_handler()
{
    ui::dialog::DialogHandler handler;
    handler.open_file = [this](const ui::dialog::Options& opts) -> Optional<Path> {
        recorded.push_back({"open_file", opts.title, "", ui::StatusRole::Info});
        if (!open_file_results.empty()) {
            auto res = std::move(open_file_results.front());
            open_file_results.pop_front();
            return res;
        }
        return std::nullopt;
    };
    handler.save_file = [this](const ui::dialog::Options& opts) -> Optional<Path> {
        recorded.push_back({"save_file", opts.title, "", ui::StatusRole::Info});
        if (!save_file_results.empty()) {
            auto res = std::move(save_file_results.front());
            save_file_results.pop_front();
            return res;
        }
        return std::nullopt;
    };
    handler.select_folder = [this](const ui::dialog::Options& opts) -> Optional<Path> {
        recorded.push_back({"select_folder", opts.title, "", ui::StatusRole::Info});
        if (!select_folder_results.empty()) {
            auto res = std::move(select_folder_results.front());
            select_folder_results.pop_front();
            return res;
        }
        return std::nullopt;
    };
    handler.confirm = [this](const String& title, const String& message) -> bool {
        recorded.push_back({"confirm", title, message, ui::StatusRole::Info});
        if (!confirm_results.empty()) {
            bool res = confirm_results.front();
            confirm_results.pop_front();
            return res;
        }
        return default_confirm_result;
    };
    handler.alert = [this](const String& title, const String& message, ui::StatusRole role) {
        recorded.push_back({"alert", title, message, role});
    };
    return handler;
}

EditorTestHarness::EditorTestHarness(const EditorTestConfig& config)
{
    mockwindow::reset();
    ui::command::clear();
    reset_editor_modals();

    m_cleanup_root = config.cleanup_root;
    if (!config.project_root.empty()) {
        m_project_root = config.project_root;
        fs::create_directories(m_project_root / "Assets");
        fs::create_directories(m_project_root / "Caches");
        if (!fs::exists(m_project_root / "Project.toml")) {
            std::ofstream(m_project_root / "Project.toml") << "[project]\nname = \"EditorTestProject\"\n";
        }
    } else {
        m_project_root = create_temp_project_root();
    }

    m_dialog_guard = make_own<ui::dialog::ScopedDialogHandler>(m_dialogs.make_handler());

    ProjectConfig proj_cfg{};
    proj_cfg.root                = m_project_root;
    proj_cfg.title               = "Lyra Editor Test";
    proj_cfg.window_width        = config.width;
    proj_cfg.window_height       = config.height;
    proj_cfg.maximized           = false;
    proj_cfg.fullscreen          = false;
    proj_cfg.graphics_debug      = false;
    proj_cfg.graphics_validation = false;
    proj_cfg.watch_assets        = false;
    proj_cfg.create_missing_dirs = true;
    proj_cfg.window_backend      = WindowBackend::MOCK;
    proj_cfg.rhi_backend         = config.rhi_backend;
    proj_cfg.simulation_state    = SimulationState::EDIT;

    m_project = make_own<Project>(proj_cfg);
    m_app     = m_project->create_application();
    m_project->bind_layers(*m_app);

    Window* win = m_app->get_services().get<Window*>();
    m_window    = *win;
    EventLoop::bind(*win);

    if (config.mount_editor) {
        GUIDescriptor gui_desc{};
        gui_desc.window    = m_window;
        gui_desc.surface   = *m_app->get_services().get<GPUSurface*>();
        gui_desc.compiler  = *m_app->get_services().get<Compiler*>();
        gui_desc.docking   = config.docking;
        gui_desc.viewports = false;
        gui_desc.width     = config.width;
        gui_desc.height    = config.height;
        if (config.persist_layout) {
            gui_desc.layout_path = m_project->get_caches_root() / "imgui.ini";
        } else {
            gui_desc.layout_path.clear(); // disable imgui.ini persistence for test isolation
        }

        m_editor = make_own<EditorApp>(gui_desc, *m_project);
        m_editor->bind(*m_app);
    }
}

EditorTestHarness::~EditorTestHarness()
{
    if (m_app) {
        m_app->shutdown();
    }
    m_editor.reset();
    m_app.reset();
    m_project.reset();
    m_dialog_guard.reset();
    ui::command::clear();
    reset_editor_modals();

    if (m_cleanup_root && !m_project_root.empty()) {
        std::error_code ec;
        fs::remove_all(m_project_root, ec);
    }
}

bool EditorTestHarness::step(uint frames)
{
    bool alive = true;
    for (uint i = 0; i < frames; ++i) {
        alive = mockwindow::step_frame();
        if (!alive) break;
    }
    return alive;
}

void EditorTestHarness::move_mouse(Vector2 pos)
{
    mockwindow::push_mouse_move(m_window, pos.x, pos.y);
}

void EditorTestHarness::click_at(Vector2 pos, MouseButton button)
{
    mockwindow::push_mouse_move(m_window, pos.x, pos.y);
    step(1);
    mockwindow::push_mouse_button(m_window, button, ButtonState::ON);
    step(1);
    mockwindow::push_mouse_button(m_window, button, ButtonState::OFF);
    step(1);
}

void EditorTestHarness::double_click_at(Vector2 pos, MouseButton button)
{
    click_at(pos, button);
    mockwindow::push_mouse_button(m_window, button, ButtonState::ON);
    step(1);
    mockwindow::push_mouse_button(m_window, button, ButtonState::OFF);
    step(1);
}

void EditorTestHarness::drag(Vector2 from, Vector2 to, MouseButton button, uint move_steps)
{
    mockwindow::push_mouse_move(m_window, from.x, from.y);
    step(1);
    mockwindow::push_mouse_button(m_window, button, ButtonState::ON);
    step(1);

    uint steps = std::max(1u, move_steps);
    for (uint i = 1; i <= steps; ++i) {
        float   t = static_cast<float>(i) / static_cast<float>(steps);
        Vector2 p = from + (to - from) * t;
        mockwindow::push_mouse_move(m_window, p.x, p.y);
        step(1);
    }

    mockwindow::push_mouse_button(m_window, button, ButtonState::OFF);
    step(1);
}

void EditorTestHarness::press_key(KeyButton key)
{
    mockwindow::push_key(m_window, key, ButtonState::ON);
    step(1);
    mockwindow::push_key(m_window, key, ButtonState::OFF);
    step(1);
}

void EditorTestHarness::press_chord(KeyButton key, ModifierKeys modifiers)
{
    if (modifiers.contains(ModifierKey::CTRL)) mockwindow::push_key(m_window, KeyButton::CTRL, ButtonState::ON);
    if (modifiers.contains(ModifierKey::SHIFT)) mockwindow::push_key(m_window, KeyButton::SHIFT, ButtonState::ON);
    if (modifiers.contains(ModifierKey::ALT)) mockwindow::push_key(m_window, KeyButton::ALT, ButtonState::ON);
    if (modifiers.contains(ModifierKey::SUPER)) mockwindow::push_key(m_window, KeyButton::SUPER, ButtonState::ON);

    mockwindow::push_key(m_window, key, ButtonState::ON);
    step(1);

    mockwindow::push_key(m_window, key, ButtonState::OFF);
    if (modifiers.contains(ModifierKey::SUPER)) mockwindow::push_key(m_window, KeyButton::SUPER, ButtonState::OFF);
    if (modifiers.contains(ModifierKey::ALT)) mockwindow::push_key(m_window, KeyButton::ALT, ButtonState::OFF);
    if (modifiers.contains(ModifierKey::SHIFT)) mockwindow::push_key(m_window, KeyButton::SHIFT, ButtonState::OFF);
    if (modifiers.contains(ModifierKey::CTRL)) mockwindow::push_key(m_window, KeyButton::CTRL, ButtonState::OFF);
    step(1);
}

void EditorTestHarness::type_text(StringView text)
{
    for (char ch : text) {
        mockwindow::push_char(m_window, static_cast<uint>(static_cast<unsigned char>(ch)));
    }
    step(1);
}

Vector2 EditorTestHarness::scene_canvas_center() const
{
    const auto& canvas = m_editor->scene.get_canvas();
    return canvas.get_screen_pos() + canvas.get_extent() * 0.5f;
}
