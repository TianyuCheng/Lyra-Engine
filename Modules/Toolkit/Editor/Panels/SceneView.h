#pragma once

#ifndef LYRA_EDITOR_PANELS_SCENE_VIEW_H
#define LYRA_EDITOR_PANELS_SCENE_VIEW_H

#include <Lyra/Components/Camera.h>
#include <Lyra/Runtime/Application.h>
#include <Lyra/InputSystem/InputFilter.h>
#include <Lyra/UISystem/Widgets/UIGizmo.h>

#include <Lyra/Utilities/ECS.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Function.h>

#include "Common/EditorTruth.h"
#include "Common/PlaySession.h"
#include "Common/EditorActions.h"
#include "Common/ViewportCanvas.h"

namespace lyra
{
    /**
     * @brief Viewport overlay visibility settings controlled from SceneView toolbar.
     */
    struct ViewportOverlaySettings
    {
        bool show_grid             = true;
        bool show_selection_bounds = true;
        bool show_entity_icons     = true;
    };

    /**
     * @brief Dedicated viewport camera used during edit mode so navigation never mutates scene Camera entities.
     */
    struct EditorCamera
    {
        Camera  camera           = {};
        Vector3 position         = Vector3(0.0f, 3.0f, 8.0f);
        float   yaw              = 0.0f;
        float   pitch            = -18.0f;
        float   move_speed       = 10.0f;
        float   boost_multiplier = 2.5f;
        float   look_sensitivity = 0.15f;
        float   pan_speed        = 0.015f;
        float   zoom_speed       = 1.5f;

        // orientation & transform queries
        auto rotation() const -> Quaternion;
        auto forward() const -> Vector3;
        auto right() const -> Vector3;
        auto up() const -> Vector3;
        auto world_matrix() const -> Matrix4x4;

        // pose & projection mutators
        void set_pose(const Vector3& pos, float new_yaw, float new_pitch);
        void set_from_world_matrix(const Matrix4x4& xform);
        void look_at(const Vector3& eye, const Vector3& target);
        void update_projection(float aspect);
    };

    struct SceneView : public ViewportInputProvider
    {
    public:
        using GizmoCaptureQuery = Function<bool() const>;

        explicit SceneView();
        ~SceneView();

        // lifecycle
        void bind(Application& app);
        void update_pre(AppContext& context);
        void update(AppContext& context);
        void update_post(AppContext& context);
        void render_default(GPUCommandBuffer command);

        // backbuffer & canvas accessors
        auto get_backbuffer() -> Backbuffer { return canvas.get_backbuffer(); }
        auto get_canvas() -> ViewportCanvas& { return canvas; }
        auto get_canvas() const -> const ViewportCanvas& { return canvas; }

        // dedicated editor camera & preview camera selection
        auto get_editor_camera() -> EditorCamera& { return editor_camera; }
        auto get_editor_camera() const -> const EditorCamera& { return editor_camera; }
        void set_preview_camera(Entity entity) { preview_camera = entity; }
        auto get_preview_camera() const -> Entity { return preview_camera; }
        bool is_using_editor_camera(const AppContext& context) const;
        bool resolve_active_camera(
            const AppContext&         context,
            Camera&                   out_camera,
            Matrix4x4&                out_world,
            Entity*                   out_entity   = nullptr,
            Optional<CameraExposure>* out_exposure = nullptr) const;
        void update_active_camera_projection(AppContext& context, float aspect);

        // play-in-editor controls (delegated to PlaySession service)
        bool start_play_mode(AppContext& context);
        bool pause_play_mode(AppContext& context);
        bool step_play_frame(AppContext& context);
        bool stop_play_mode(AppContext& context);
        bool has_play_snapshot() const;

        // gizmo capture queries & settings
        void set_gizmo_hover_query(GizmoCaptureQuery query) { gizmo_hover_query = std::move(query); }
        void set_gizmo_using_query(GizmoCaptureQuery query) { gizmo_using_query = std::move(query); }
        void clear_gizmo_capture_query()
        {
            gizmo_hover_query = nullptr;
            gizmo_using_query = nullptr;
        }

        bool is_gizmo_drawn() const { return gizmo_drawn; }
        bool is_gizmo_using() const { return gizmo_using_query ? gizmo_using_query() : false; }
        bool is_gizmo_hovered() const { return gizmo_hover_query ? gizmo_hover_query() : false; }
        bool is_gizmo_captured() const { return is_gizmo_hovered() || is_gizmo_using(); }

        auto get_gizmo_operation() const -> ui::gizmo::Operation { return gizmo_operation; }
        void set_gizmo_operation(ui::gizmo::Operation op) { gizmo_operation = op; }
        auto get_gizmo_mode() const -> ui::gizmo::Mode { return gizmo_mode; }
        void set_gizmo_mode(ui::gizmo::Mode mode) { gizmo_mode = mode; }
        auto get_snap_settings() const -> const ui::gizmo::SnapSettings& { return gizmo_snap; }
        auto get_snap_settings() -> ui::gizmo::SnapSettings& { return gizmo_snap; }
        bool is_snap_effective() const;

        // viewport overlay settings & marquee selection
        auto get_overlay_settings() const -> const ViewportOverlaySettings& { return overlays; }
        auto get_overlay_settings() -> ViewportOverlaySettings& { return overlays; }
        bool is_marquee_selecting() const { return marquee_active; }
        auto select_entities_in_rect(AppContext& context, Vector2 rect_min, Vector2 rect_max, bool additive = false) -> Vector<Entity>;

        // ViewportInputProvider overrides & input state queries
        bool is_canvas_hovered() const override { return canvas.is_hovered(); }
        bool is_overlay_interacting() const override { return is_gizmo_captured() || overlay_locked; }
        bool is_overlay_locked() const override { return overlay_locked; }
        bool is_mouse_nav_active() const override { return mouse_nav_active; }
        bool is_keyboard_nav_active() const override { return keyboard_nav_active; }

        bool is_viewport_active() const { return viewport_active; }
        bool is_viewport_dragging() const { return viewport_dragging; }
        bool is_camera_capturing() const { return camera_capturing; }

    private:
        enum struct StepState : ubyte
        {
            NONE,
            REQUESTED,
            ARMED,
            EXECUTING,
        };

        struct GizmoDragSnapshot
        {
            Entity         entity = entt::null;
            EntitySnapshot before;
        };

        void render_toolbar(AppContext& context, bool playing);
        void render_camera_picker_modal(AppContext& context);
        void render_viewport_settings_modal(AppContext& context);
        void draw_viewport_overlays(AppContext& context);
        void sync_editor_camera_from_scene(const World& world);
        void update_editor_camera(AppContext& context, bool mmb_down);

        void handle_shortcuts(AppContext& context);
        void handle_gizmo(AppContext& context);
        void finish_gizmo_drag(AppContext& context);
        void handle_picking(AppContext& context);
        void pick_entity_at_screen_pos(AppContext& context, Vector2 screen_point);

    private:
        ViewportCanvas            canvas;
        EditorCamera              editor_camera       = {};
        Entity                    preview_camera      = entt::null;
        bool                      pending_camera_sync = true;
        bool                      show_camera_picker  = false;
        bool                      open_camera_picker  = false;
        bool                      show_view_settings  = false;
        bool                      open_view_settings  = false;
        ViewportOverlaySettings   overlays            = {};
        bool                      marquee_pressed     = false;
        bool                      marquee_active      = false;
        Vector2                   marquee_start       = Vector2(0.0f);
        PlaySession*              bound_play_session  = nullptr;
        PlaySession               fallback_session    = {};
        bool                      in_update_pass      = false;
        Ref<bool>                 alive_token         = make_ref<bool>(true);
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
