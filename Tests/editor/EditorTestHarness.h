#pragma once

#ifndef LYRA_TESTS_EDITOR_TEST_HARNESS_H
#define LYRA_TESTS_EDITOR_TEST_HARNESS_H

#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Windowing.hpp>
#include <Lyra/InputSystem.hpp>

#include "EditorApp.h"

namespace lyra::testing
{
    struct RecordedDialog
    {
        String         kind; ///< "open_file", "save_file", "confirm", "alert", etc.
        String         title;
        String         message;
        ui::StatusRole role = ui::StatusRole::Info;
    };

    /// @brief Mock dialog controller installed by EditorTestHarness so OS dialogs never block tests.
    struct MockDialogController
    {
        bool                   default_confirm_result = false;
        Deque<bool>            confirm_results;
        Deque<Optional<Path>>  open_file_results;
        Deque<Optional<Path>>  save_file_results;
        Deque<Optional<Path>>  select_folder_results;
        Vector<RecordedDialog> recorded;

        void push_confirm(bool answer) { confirm_results.push_back(answer); }
        void push_open_file(Optional<Path> path) { open_file_results.push_back(std::move(path)); }
        void push_save_file(Optional<Path> path) { save_file_results.push_back(std::move(path)); }
        void clear_recorded() { recorded.clear(); }

        auto make_handler() -> ui::dialog::DialogHandler;
    };

    struct EditorTestConfig
    {
        uint       width          = 1280;
        uint       height         = 720;
        bool       docking        = true;
        bool       mount_editor   = true;
        bool       persist_layout = false;
        Path       project_root   = {};
        bool       cleanup_root   = true;
        RHIBackend rhi_backend    = RHIBackend::MOCKGPU;
    };

    /// @brief Reusable headless test harness for driving Lyra Editor panels and full-editor workflows
    ///        deterministically on MockWindow + MockGPU without OS windows or modal dialogs.
    struct EditorTestHarness
    {
    public:
        explicit EditorTestHarness(const EditorTestConfig& config = {});
        ~EditorTestHarness();

        EditorTestHarness(const EditorTestHarness&)            = delete;
        EditorTestHarness& operator=(const EditorTestHarness&) = delete;

        // Frame stepping
        bool step(uint frames = 1);

        // Input injection (in window coordinates)
        void move_mouse(Vector2 pos);
        void click_at(Vector2 pos, MouseButton button = MouseButton::LEFT);
        void double_click_at(Vector2 pos, MouseButton button = MouseButton::LEFT);
        void drag(Vector2 from, Vector2 to, MouseButton button = MouseButton::LEFT, uint move_steps = 3);
        void press_key(KeyButton key);
        void press_chord(KeyButton key, ModifierKeys modifiers);
        void type_text(StringView text);

        // Scene viewport convenience
        auto scene_canvas_center() const -> Vector2;

        // Accessors
        auto app() -> Application& { return *m_app; }
        auto context() -> AppContext& { return m_app->get_context(); }
        auto project() -> Project& { return *m_project; }
        auto editor() -> EditorApp& { return *m_editor; }
        auto window() -> Window& { return *m_app->get_services().get<Window*>(); }
        auto window_handle() const -> WindowHandle { return m_window; }
        auto project_root() const -> const Path& { return m_project_root; }
        auto dialogs() -> MockDialogController& { return m_dialogs; }

        auto gui() -> GUIRenderer& { return *m_app->get_services().get<GUIRenderer*>(); }
        auto world() -> World& { return *m_app->get_services().get<World*>(); }
        auto scene_tree() -> SceneTree& { return *m_app->get_services().get<SceneTree*>(); }
        auto scene_manager() -> SceneManager& { return *m_app->get_services().get<SceneManager*>(); }
        auto asset_server() -> AssetServer& { return *m_app->get_services().get<AssetServer*>(); }
        auto renderer_manager() -> RendererManager& { return *m_app->get_services().get<RendererManager*>(); }
        auto frame_time() -> FrameTimeContext& { return *m_app->get_services().get<FrameTimeContext*>(); }
        auto selection() -> HierarchyView::Selection& { return m_editor->hierarchy.current_selection; }

    private:
        Path                                 m_project_root;
        bool                                 m_cleanup_root = true;
        MockDialogController                 m_dialogs;
        Own<ui::dialog::ScopedDialogHandler> m_dialog_guard;
        Own<Project>                         m_project;
        Own<Application>                     m_app;
        Own<EditorApp>                       m_editor;
        WindowHandle                         m_window;
    };

} // namespace lyra::testing

#endif // LYRA_TESTS_EDITOR_TEST_HARNESS_H
