#pragma once

#ifndef LYRA_EDITOR_PANELS_SCENE_VIEW_H
#define LYRA_EDITOR_PANELS_SCENE_VIEW_H

// local imports
#include <Lyra/Utilities/ECS.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/InputSystem/InputFilter.h>
#include <Lyra/UISystem/Widgets/UIGizmo.h>

#include "Common/EditorTruth.h"
#include "Common/ViewportCanvas.h"

namespace lyra
{
    struct SceneView : public ViewportInputProvider
    {
    public:
        using GizmoCaptureQuery = Function<bool() const>;

        explicit SceneView();

        void bind(Application& app);

        void update(AppContext& context);

        void render_default(GPUCommandBuffer command);

        Backbuffer get_backbuffer()
        {
            return canvas.get_backbuffer();
        }

        void set_gizmo_hover_query(GizmoCaptureQuery query) { gizmo_hover_query = std::move(query); }
        void set_gizmo_using_query(GizmoCaptureQuery query) { gizmo_using_query = std::move(query); }
        void clear_gizmo_capture_query()
        {
            gizmo_hover_query = nullptr;
            gizmo_using_query = nullptr;
        }

        bool is_gizmo_using() const { return gizmo_using_query ? gizmo_using_query() : false; }
        bool is_gizmo_hovered() const { return gizmo_hover_query ? gizmo_hover_query() : false; }
        bool is_gizmo_captured() const { return is_gizmo_hovered() || is_gizmo_using(); }

        bool is_canvas_hovered() const override { return canvas.is_hovered(); }
        bool is_overlay_interacting() const override { return is_gizmo_captured() || overlay_locked; }
        bool is_overlay_locked() const override { return overlay_locked; }
        bool is_mouse_nav_active() const override { return mouse_nav_active; }
        bool is_keyboard_nav_active() const override { return keyboard_nav_active; }

        bool is_viewport_active() const { return viewport_active; }
        bool is_viewport_dragging() const { return viewport_dragging; }
        bool is_camera_capturing() const { return camera_capturing; }

        auto&       get_canvas() { return canvas; }
        const auto& get_canvas() const { return canvas; }

        auto get_gizmo_operation() const -> ui::gizmo::Operation { return gizmo_operation; }
        void set_gizmo_operation(ui::gizmo::Operation op) { gizmo_operation = op; }
        auto get_gizmo_mode() const -> ui::gizmo::Mode { return gizmo_mode; }
        void set_gizmo_mode(ui::gizmo::Mode mode) { gizmo_mode = mode; }
        auto get_snap_settings() const -> const ui::gizmo::SnapSettings& { return gizmo_snap; }
        auto get_snap_settings() -> ui::gizmo::SnapSettings& { return gizmo_snap; }

    private:
        void render_toolbar(AppContext& context, bool playing);

        void handle_shortcuts(AppContext& context);
        void handle_gizmo(AppContext& context);
        void finish_gizmo_drag(AppContext& context);
        void handle_picking(AppContext& context);

    private:
        struct GizmoDragSnapshot
        {
            Entity         entity = entt::null;
            EntitySnapshot before;
        };

        ViewportCanvas            canvas;
        GizmoCaptureQuery         gizmo_hover_query   = nullptr;
        GizmoCaptureQuery         gizmo_using_query   = nullptr;
        bool                      gizmo_drawn         = false;
        bool                      gizmo_dragging      = false;
        Vector<GizmoDragSnapshot> gizmo_drag_entries  = {};
        bool                      overlay_locked      = false;
        bool                      viewport_dragging   = false;
        bool                      camera_capturing    = false;
        Vector2                   captured_cursor_pos = Vector2(0.0f);
        bool                      viewport_active     = false;
        bool                      mouse_nav_active    = false;
        bool                      keyboard_nav_active = false;

        ui::gizmo::Operation    gizmo_operation = ui::gizmo::Operation::Translate;
        ui::gizmo::Mode         gizmo_mode      = ui::gizmo::Mode::Local;
        ui::gizmo::SnapSettings gizmo_snap      = {};
    };
} // namespace lyra

#endif // LYRA_EDITOR_PANELS_SCENE_VIEW_H
