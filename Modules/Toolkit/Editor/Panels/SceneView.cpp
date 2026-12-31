#include <Lyra/Scene.hpp>
#include <Lyra/Assets.hpp>
#include <Lyra/Runtime.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/UISystem.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Components.hpp>
#include <Lyra/InputSystem.hpp>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Geometry.h>
#include <Lyra/Utilities/Intersect.h>

#include "SceneView.h"
#include "HierarchyView.h"
#include "Common/EditorTruth.h"
#include "Common/EditorActions.h"

#define LYRA_SCENE_WINDOW_NAME   (LYRA_ICON_SCENE " Scene")
#define LYRA_CAMERA_MODAL_NAME   (LYRA_ICON_CAMERA " Viewport Camera")
#define LYRA_VIEW_SETTINGS_MODAL (LYRA_ICON_SETTINGS " Viewport Settings")

using namespace lyra;

static bool project_world_to_canvas(
    const Matrix4x4& view_proj,
    const Vector3&   world_pos,
    Vector2          canvas_pos,
    Vector2          canvas_extent,
    Vector2&         out_screen)
{
    Vector4 clip = view_proj * Vector4(world_pos, 1.0f);
    if (clip.w <= 1e-5f) {
        return false;
    }
    Vector3 ndc = Vector3(clip) / clip.w;
    if (ndc.z < 0.0f || ndc.z > 1.0f) {
        return false;
    }
    out_screen.x = canvas_pos.x + (ndc.x * 0.5f + 0.5f) * canvas_extent.x;
    out_screen.y = canvas_pos.y + (0.5f - ndc.y * 0.5f) * canvas_extent.y;
    return true;
}

static Bounds3D compute_entity_local_bounds(const World& world, AssetServer* ams, Entity entity)
{
    if (auto mesh_comp = world.registry.try_get<Mesh>(entity)) {
        const MeshAsset*     asset = nullptr;
        Ref<const MeshAsset> asset_pin;
        if (const auto proc = find_procedural_mesh(mesh_comp->mesh.guid)) {
            asset = proc;
        } else if (ams && mesh_comp->mesh.valid()) {
            asset_pin = ams->get_asset(mesh_comp->mesh);
            asset     = asset_pin.get();
        }
        if (asset) {
            Vector3 ext = asset->max_bounds - asset->min_bounds;
            if (ext.x > 1e-4f || ext.y > 1e-4f || ext.z > 1e-4f) {
                return Bounds3D(asset->min_bounds, asset->max_bounds);
            }
        }
        return Bounds3D(Vector3(-0.5f), Vector3(0.5f));
    }
    return Bounds3D(Vector3(-0.3f), Vector3(0.3f));
}

static void recompute_camera_projection(Camera& cam, float aspect)
{
    if (aspect <= 0.0f) {
        return;
    }
    cam.aspect = aspect;
    if (cam.type == ProjectionType::PERSPECTIVE) {
        cam.projection = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);
    } else {
        float half_size = cam.size * 0.5f;
        cam.projection  = glm::ortho(-half_size * cam.aspect, half_size * cam.aspect, -half_size, half_size, cam.near_plane, cam.far_plane);
    }
}

static Entity find_primary_scene_camera(const World& world)
{
    Entity best_active   = entt::null;
    int    best_priority = std::numeric_limits<int>::min();
    Entity first_camera  = entt::null;

    auto view = world.registry.view<Camera, TransformWorld>();
    for (Entity entity : view) {
        if (first_camera == entt::null) {
            first_camera = entity;
        }
        const auto& cam = view.get<Camera>(entity);
        if (cam.active && (best_active == entt::null || cam.priority > best_priority)) {
            best_active   = entity;
            best_priority = cam.priority;
        }
    }

    return (best_active != entt::null) ? best_active : first_camera;
}

static String get_camera_display_name(const World& world, Entity entity)
{
    if (entity == entt::null || !world.registry.valid(entity)) {
        return "Editor Camera";
    }
    if (auto name_comp = world.registry.try_get<NodeName>(entity)) {
        if (!name_comp->name.empty()) {
            return name_comp->name;
        }
    }
    return "Camera " + std::to_string(static_cast<uint>(entity));
}

// -----------------------------------------------------------------------------
// EditorCamera
// -----------------------------------------------------------------------------

Quaternion EditorCamera::rotation() const
{
    Quaternion q_yaw   = glm::angleAxis(glm::radians(yaw), Vector3(0.0f, 1.0f, 0.0f));
    Quaternion q_pitch = glm::angleAxis(glm::radians(pitch), Vector3(1.0f, 0.0f, 0.0f));
    return glm::normalize(q_yaw * q_pitch);
}

Vector3 EditorCamera::forward() const
{
    return glm::normalize(Vector3(rotation() * glm::vec3(0.0f, 0.0f, -1.0f)));
}

Vector3 EditorCamera::right() const
{
    return glm::normalize(Vector3(rotation() * glm::vec3(1.0f, 0.0f, 0.0f)));
}

Vector3 EditorCamera::up() const
{
    return glm::normalize(Vector3(rotation() * glm::vec3(0.0f, 1.0f, 0.0f)));
}

Matrix4x4 EditorCamera::world_matrix() const
{
    return glm::translate(Matrix4x4(1.0f), position) * Matrix4x4(glm::toMat4(rotation()));
}

void EditorCamera::set_pose(const Vector3& pos, float new_yaw, float new_pitch)
{
    position = pos;
    yaw      = new_yaw;
    pitch    = std::clamp(new_pitch, -89.0f, 89.0f);
}

void EditorCamera::set_from_world_matrix(const Matrix4x4& xform)
{
    position    = Vector3(xform[3]);
    Vector3 fwd = -Vector3(xform[2]);
    if (glm::length(fwd) < 1e-4f) {
        fwd = Vector3(0.0f, 0.0f, -1.0f);
    } else {
        fwd = glm::normalize(fwd);
    }

    pitch = std::clamp(glm::degrees(std::asin(std::clamp(fwd.y, -1.0f, 1.0f))), -89.0f, 89.0f);
    yaw   = glm::degrees(std::atan2(-fwd.x, -fwd.z));
}

void EditorCamera::look_at(const Vector3& eye, const Vector3& target)
{
    position    = eye;
    Vector3 dir = target - eye;
    if (glm::length(dir) < 1e-4f) {
        dir = Vector3(0.0f, 0.0f, -1.0f);
    } else {
        dir = glm::normalize(dir);
    }

    pitch = std::clamp(glm::degrees(std::asin(std::clamp(dir.y, -1.0f, 1.0f))), -89.0f, 89.0f);
    yaw   = glm::degrees(std::atan2(-dir.x, -dir.z));
}

void EditorCamera::update_projection(float aspect)
{
    recompute_camera_projection(camera, aspect);
}

// -----------------------------------------------------------------------------
// SceneView
// -----------------------------------------------------------------------------

SceneView::SceneView()
{
    editor_camera.update_projection(16.0f / 9.0f);
}

SceneView::~SceneView()
{
    if (alive_token) {
        *alive_token = false;
    }
}

void SceneView::bind(Application& app)
{
    // save viewport provider and scene view into services
    app.get_services().add<ViewportInputProvider*>(this);
    app.get_services().add<SceneView*>(this);

    // register gizmo hover and usage queries to delegate to ui::gizmo only when a gizmo was drawn
    set_gizmo_hover_query([this]() {
        return gizmo_drawn && ui::gizmo::is_over();
    });
    set_gizmo_using_query([this]() {
        return gizmo_drawn && ui::gizmo::is_using();
    });

    // reset play snapshot & sync editor camera when a new active scene is loaded
    if (auto scene_mgr = app.get_services().try_get<SceneManager*>()) {
        auto alive = alive_token;
        scene_mgr->on_loaded([this, alive, scene_mgr](SceneInstanceID id) {
            if (!alive || !*alive) {
                return;
            }
            if (auto inst = scene_mgr->get_instance(id); inst && inst->is_active) {
                play_snapshot       = {};
                step_state          = StepState::NONE;
                preview_camera      = entt::null;
                pending_camera_sync = true;
            }
        });
    }

    // bind layout manager and play-step events
    app.bind<AppEvent::UPDATE_PRE, &SceneView::update_pre>(*this);
    app.bind<AppEvent::UPDATE, &SceneView::update>(*this);
    app.bind<AppEvent::UPDATE_POST, &SceneView::update_post>(*this);

    // create canvas frames for SceneView
    canvas.init(app.get_graphics_descriptor().frames);
}

bool SceneView::is_using_editor_camera(const AppContext& context) const
{
    auto            scripting = context.services.try_get<ScriptLayer*>();
    auto            world     = context.services.try_get<World*>();
    SimulationState sim_state = scripting ? scripting->get_simulation_state() : SimulationState::EDIT;

    if (world && preview_camera != entt::null &&
        world->registry.valid(preview_camera) &&
        world->registry.any_of<Camera>(preview_camera) &&
        world->registry.any_of<TransformWorld>(preview_camera)) {
        return false;
    }

    if (sim_state != SimulationState::EDIT && world) {
        if (find_primary_scene_camera(*world) != entt::null) {
            return false;
        }
    }

    return true;
}

bool SceneView::resolve_active_camera(
    const AppContext&         context,
    Camera&                   out_camera,
    Matrix4x4&                out_world,
    Entity*                   out_entity,
    Optional<CameraExposure>* out_exposure) const
{
    auto            scripting = context.services.try_get<ScriptLayer*>();
    auto            world     = context.services.try_get<World*>();
    SimulationState sim_state = scripting ? scripting->get_simulation_state() : SimulationState::EDIT;

    Entity resolved = entt::null;
    if (world && preview_camera != entt::null &&
        world->registry.valid(preview_camera) &&
        world->registry.any_of<Camera>(preview_camera) &&
        world->registry.any_of<TransformWorld>(preview_camera)) {
        resolved = preview_camera;
    } else if (sim_state != SimulationState::EDIT && world) {
        resolved = find_primary_scene_camera(*world);
    }

    if (resolved != entt::null && world) {
        out_camera = world->registry.get<Camera>(resolved);
        out_world  = world->registry.get<TransformWorld>(resolved).xform;
        if (out_entity) {
            *out_entity = resolved;
        }
        if (out_exposure) {
            if (auto exp = world->registry.try_get<CameraExposure>(resolved)) {
                *out_exposure = *exp;
            } else {
                *out_exposure = std::nullopt;
            }
        }
        return true;
    }

    out_camera = editor_camera.camera;
    out_world  = editor_camera.world_matrix();
    if (out_entity) {
        *out_entity = entt::null;
    }
    if (out_exposure) {
        *out_exposure = std::nullopt;
    }
    return true;
}

void SceneView::update_active_camera_projection(AppContext& context, float aspect)
{
    if (aspect <= 0.0f) {
        return;
    }

    editor_camera.update_projection(aspect);

    auto world = context.services.try_get<World*>();
    if (!world) {
        return;
    }

    if (preview_camera != entt::null &&
        (!world->registry.valid(preview_camera) || !world->registry.any_of<Camera>(preview_camera))) {
        preview_camera = entt::null;
    }

    auto cam_view = world->registry.view<Camera>();
    for (Entity cam_ent : cam_view) {
        recompute_camera_projection(cam_view.get<Camera>(cam_ent), aspect);
    }
}

bool SceneView::start_play_mode(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!scripting) {
        if (clock) {
            clock->paused = false;
        }
        return false;
    }

    SimulationState sim_state = scripting->get_simulation_state();
    step_state                = StepState::NONE;

    if (sim_state == SimulationState::PLAY) {
        return true;
    }

    if (sim_state == SimulationState::EDIT) {
        finish_gizmo_drag(context);
        if (auto truth = context.services.try_get<EditorTruth*>()) {
            truth->cancel_modify();
        }
        play_snapshot = capture_play_snapshot(context, preview_camera);
    }

    if (clock) {
        clock->paused = false;
    }
    scripting->set_simulation_state(SimulationState::PLAY);
    return true;
}

bool SceneView::pause_play_mode(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    step_state = StepState::NONE;
    if (clock) {
        clock->paused = true;
    }
    if (scripting) {
        scripting->set_simulation_state(SimulationState::PAUSED);
        return true;
    }
    return false;
}

bool SceneView::step_play_frame(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();
    if (!scripting || scripting->get_simulation_state() != SimulationState::PAUSED) {
        return false;
    }

    if (in_update_pass) {
        // defer unpause until UPDATE_POST so the stepped frame runs a full PRE -> UPDATE -> POST cycle
        step_state = StepState::REQUESTED;
    } else {
        step_state = StepState::ARMED;
        if (clock) {
            clock->paused = false;
        }
        scripting->set_simulation_state(SimulationState::PLAY);
    }
    return true;
}

bool SceneView::stop_play_mode(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    finish_gizmo_drag(context);
    step_state = StepState::NONE;

    if (play_snapshot.active) {
        Entity restored_preview = entt::null;
        (void)restore_play_snapshot(context, play_snapshot, &restored_preview);
        preview_camera = restored_preview;
        play_snapshot  = {};
    }

    if (clock) {
        clock->total_time = 0.0f;
        clock->paused     = false;
    }
    if (scripting) {
        scripting->reset();
        scripting->set_simulation_state(SimulationState::EDIT);
        return true;
    }
    return false;
}

void SceneView::update_pre(AppContext&)
{
    if (step_state == StepState::ARMED) {
        step_state = StepState::EXECUTING;
    }
}

void SceneView::update_post(AppContext& context)
{
    auto clock     = context.services.try_get<FrameTimeContext*>();
    auto scripting = context.services.try_get<ScriptLayer*>();

    if (step_state == StepState::EXECUTING) {
        step_state = StepState::NONE;
        if (clock) {
            clock->paused = true;
        }
        if (scripting) {
            scripting->set_simulation_state(SimulationState::PAUSED);
        }
    } else if (step_state == StepState::REQUESTED) {
        step_state = StepState::ARMED;
        if (clock) {
            clock->paused = false;
        }
        if (scripting) {
            scripting->set_simulation_state(SimulationState::PLAY);
        }
    }
}

void SceneView::sync_editor_camera_from_scene(const World& world)
{
    if (!pending_camera_sync) {
        return;
    }
    pending_camera_sync = false;

    Entity cam_ent = find_primary_scene_camera(world);
    if (cam_ent != entt::null) {
        const auto& tw = world.registry.get<TransformWorld>(cam_ent);
        editor_camera.set_from_world_matrix(tw.xform);
        const auto& cam          = world.registry.get<Camera>(cam_ent);
        editor_camera.camera.fov = cam.fov;
    }
}

void SceneView::update_editor_camera(AppContext& context, bool mmb_down)
{
    if (!is_using_editor_camera(context)) {
        return;
    }

    auto input = context.services.try_get<InputManager*>();
    auto clock = context.services.try_get<FrameTimeContext*>();
    if (!input) {
        return;
    }

    float dt = (clock && clock->delta_time > 0.0f) ? clock->delta_time : (1.0f / 60.0f);

    if (camera_capturing) {
        Vector2 look_delta = input->get_axis_2d(InputAxis2D::LOOK);
        editor_camera.yaw -= look_delta.x * editor_camera.look_sensitivity;
        editor_camera.pitch = std::clamp(editor_camera.pitch - look_delta.y * editor_camera.look_sensitivity, -89.0f, 89.0f);

        Vector2 move_2d   = input->get_axis_2d(InputAxis2D::MOVE);
        float   elevation = input->get_axis(InputAxis::ELEVATION);
        Vector3 move_dir  = editor_camera.forward() * move_2d.y + editor_camera.right() * move_2d.x + Vector3(0.0f, 1.0f, 0.0f) * elevation;
        if (glm::dot(move_dir, move_dir) > 1e-6f) {
            float speed = editor_camera.move_speed;
            if (input->is_action_down(InputAction::SPRINT)) {
                speed *= editor_camera.boost_multiplier;
            }
            editor_camera.position += glm::normalize(move_dir) * speed * dt;
        }
    } else if (viewport_dragging && mmb_down) {
        Vector2 pan_delta = input->get_axis_2d(InputAxis2D::LOOK);
        if (glm::dot(pan_delta, pan_delta) > 1e-6f) {
            editor_camera.position -= editor_camera.right() * (pan_delta.x * editor_camera.pan_speed);
            editor_camera.position += editor_camera.up() * (pan_delta.y * editor_camera.pan_speed);
        }
    }

    if (canvas.is_hovered() && !is_overlay_interacting()) {
        float zoom = input->get_axis(InputAxis::ZOOM);
        if (std::abs(zoom) > 1e-4f) {
            editor_camera.position += editor_camera.forward() * (zoom * editor_camera.zoom_speed);
        }
    }
}

void SceneView::render_camera_picker_modal(AppContext& context)
{
    if (open_camera_picker) {
        ui::open_modal(LYRA_CAMERA_MODAL_NAME);
        open_camera_picker = false;
    }

    if (!show_camera_picker) {
        return;
    }

    auto world = context.services.try_get<World*>();
    ui::modal(LYRA_CAMERA_MODAL_NAME, &show_camera_picker, [&]() {
        bool is_editor_cam = (preview_camera == entt::null);
        ui::button(LYRA_ICON_CAMERA " Editor Camera", [&]() {
            preview_camera     = entt::null;
            show_camera_picker = false;
            ui::close_modal();
        },
            is_editor_cam ? ui::ButtonRole::Primary : ui::ButtonRole::Standard);

        if (world) {
            auto cam_view = world->registry.view<Camera, TransformWorld>();
            bool has_any  = false;
            for (Entity cam_ent : cam_view) {
                if (!has_any) {
                    ui::separator();
                    ui::label("Scene Cameras", ui::StatusRole::Muted);
                    has_any = true;
                }
                String label    = String(LYRA_ICON_CAMERA) + " " + get_camera_display_name(*world, cam_ent);
                bool   selected = (preview_camera == cam_ent);
                ui::button(label.c_str(), [&, cam_ent]() {
                    preview_camera     = cam_ent;
                    show_camera_picker = false;
                    ui::close_modal();
                },
                    selected ? ui::ButtonRole::Primary : ui::ButtonRole::Standard);
            }
        }

        ui::separator();
        ui::row(ui::Alignment::End, [&]() {
            ui::button("Close", [&]() {
                show_camera_picker = false;
                ui::close_modal();
            });
        });
    });
}

void SceneView::render_toolbar(AppContext& context, bool)
{
    auto            world     = context.services.try_get<World*>();
    auto            scene_mgr = context.services.try_get<SceneManager*>();
    auto            scripting = context.services.try_get<ScriptLayer*>();
    SimulationState sim_state = scripting ? scripting->get_simulation_state() : SimulationState::EDIT;
    bool            is_play   = (sim_state == SimulationState::PLAY);
    bool            is_paused = (sim_state == SimulationState::PAUSED);

    ui::row([&]() {
        String scene_title = (scene_mgr && !scene_mgr->get_active_name().empty())
                                 ? scene_mgr->get_active_name()
                                 : "Untitled";
        if (scene_mgr && scene_mgr->is_dirty()) {
            scene_title += " *";
        }
        ui::label(LYRA_ICON_SCENE);
        ui::label(scene_title.c_str(), ui::StatusRole::Muted);
        ui::spacer();

        // transform tool modes: Translate (W), Rotate (E), Scale (R)
        bool is_translate = (gizmo_operation == ui::gizmo::Operation::Translate);
        ui::toggle_button("T", is_translate, [&](bool val) {
            if (val) gizmo_operation = ui::gizmo::Operation::Translate;
        });

        bool is_rotate = (gizmo_operation == ui::gizmo::Operation::Rotate);
        ui::toggle_button("R", is_rotate, [&](bool val) {
            if (val) gizmo_operation = ui::gizmo::Operation::Rotate;
        });

        bool is_scale = (gizmo_operation == ui::gizmo::Operation::Scale);
        ui::toggle_button("S", is_scale, [&](bool val) {
            if (val) gizmo_operation = ui::gizmo::Operation::Scale;
        });

        ui::separator();

        // coordinate space mode: Local vs World
        bool is_local = (gizmo_mode == ui::gizmo::Mode::Local);
        ui::toggle_button(is_local ? "Local" : "World", is_local, [&](bool val) {
            gizmo_mode = val ? ui::gizmo::Mode::Local : ui::gizmo::Mode::World;
        });

        // snapping toggle + temporary hold-Ctrl indicator
        ui::toggle_button("Snap", gizmo_snap.snap_enabled, [&](bool val) {
            gizmo_snap.snap_enabled = val;
        });
        ui::tooltip("Toggle Snap (Hold Ctrl/Cmd during drag to temporarily invert)");

        ui::separator();

        // grid overlay toggle
        ui::toggle_button("Grid", overlays.show_grid, [&](bool val) {
            overlays.show_grid = val;
        });

        // perspective / orthographic editor camera toggle
        bool is_ortho = (editor_camera.camera.type == ProjectionType::ORTHOGRAPHIC);
        ui::toggle_button(is_ortho ? "Ortho" : "Persp", is_ortho, [&](bool val) {
            editor_camera.camera.type = val ? ProjectionType::ORTHOGRAPHIC : ProjectionType::PERSPECTIVE;
            Vector2 ext               = canvas.get_extent();
            if (ext.x > 0.0f && ext.y > 0.0f) {
                editor_camera.update_projection(ext.x / ext.y);
            }
        });
        ui::tooltip("Toggle Editor Camera Perspective / Orthographic");

        // viewport snap, overlay & camera settings modal
        ui::icon_button(LYRA_ICON_SETTINGS, [&]() {
            show_view_settings = true;
            open_view_settings = true;
        },
            "Viewport Settings (Snap, Overlays, Camera Speed)", ui::ButtonRole::Ghost);

        ui::separator();

        // viewport camera selector (left-click picker modal, right-click flyout menu)
        String active_cam_label = String(LYRA_ICON_CAMERA) + " ";
        if (world && preview_camera != entt::null && world->registry.valid(preview_camera) && world->registry.any_of<Camera>(preview_camera)) {
            active_cam_label += get_camera_display_name(*world, preview_camera);
        } else if (sim_state != SimulationState::EDIT && world) {
            Entity play_cam = find_primary_scene_camera(*world);
            active_cam_label += (play_cam != entt::null) ? get_camera_display_name(*world, play_cam) : "Editor Camera";
        } else {
            active_cam_label += "Editor Camera";
        }

        ui::button(active_cam_label.c_str(), [&]() {
            show_camera_picker = true;
            open_camera_picker = true;
        },
            preview_camera != entt::null ? ui::ButtonRole::Primary : ui::ButtonRole::Standard);
        ui::tooltip("Viewport Camera (Click or Right-Click to switch)");
        ui::item_context_menu([&]() {
            ui::menu_check_item("Editor Camera", preview_camera == entt::null, [&](const bool&) {
                preview_camera = entt::null;
            });
            if (world) {
                auto cam_view = world->registry.view<Camera, TransformWorld>();
                bool added    = false;
                for (Entity cam_ent : cam_view) {
                    if (!added) {
                        ui::separator();
                        added = true;
                    }
                    String cam_name = get_camera_display_name(*world, cam_ent);
                    ui::menu_check_item(cam_name.c_str(), preview_camera == cam_ent, [&, cam_ent](const bool&) {
                        preview_camera = cam_ent;
                    });
                }
            }
        });

        ui::spacer();

        ui::icon_button(LYRA_ICON_PLAY, [&]() {
            (void)start_play_mode(context);
        },
            is_paused ? "Resume" : "Play", is_play ? ui::ButtonRole::Success : ui::ButtonRole::Standard);

        ui::icon_button(LYRA_ICON_PAUSE, [&]() {
            (void)pause_play_mode(context);
        },
            "Pause", is_play || is_paused, is_paused ? ui::ButtonRole::Warning : ui::ButtonRole::Standard);

        ui::icon_button(LYRA_ICON_NAV_FORWARD, [&]() {
            (void)step_play_frame(context);
        },
            "Step Frame", is_paused, ui::ButtonRole::Standard);

        ui::icon_button(LYRA_ICON_RESTART, [&]() {
            (void)stop_play_mode(context);
        },
            "Stop (Restore Scene)", is_play || is_paused || play_snapshot.active, ui::ButtonRole::Standard);
        ui::spacer();
    });
}

bool SceneView::is_snap_effective() const
{
    return gizmo_snap.snap_enabled ^ ui::is_key_down(KeyButton::CTRL);
}

void SceneView::render_viewport_settings_modal(AppContext&)
{
    if (open_view_settings) {
        ui::open_modal(LYRA_VIEW_SETTINGS_MODAL);
        open_view_settings = false;
    }

    if (!show_view_settings) {
        return;
    }

    ui::modal(LYRA_VIEW_SETTINGS_MODAL, &show_view_settings, [&]() {
        ui::section("Snap Increments", LYRA_ICON_TRANSFORM, [&]() {
            ui::properties([&]() {
                ui::toggle("Snap Enabled", gizmo_snap.snap_enabled);
                ui::VectorConfig t_cfg{0.1f, 0.01f, 100.0f, 1.0f};
                ui::vec3("Translate", gizmo_snap.translation_snap, t_cfg);
                ui::ScalarConfig r_cfg{1.0f, 1.0f, 90.0f, 15.0f};
                ui::number("Rotate (deg)", gizmo_snap.rotation_snap, r_cfg);
                ui::ScalarConfig s_cfg{0.05f, 0.01f, 10.0f, 0.1f};
                ui::number("Scale", gizmo_snap.scale_snap, s_cfg);
            });
        });

        ui::section("Viewport Overlays", LYRA_ICON_SCENE, [&]() {
            ui::properties([&]() {
                ui::toggle("Show Grid", overlays.show_grid);
                ui::toggle("Selection Bounds", overlays.show_selection_bounds);
                ui::toggle("Light / Camera Icons", overlays.show_entity_icons);
            });
        });

        ui::section("Editor Camera", LYRA_ICON_CAMERA, [&]() {
            ui::properties([&]() {
                ui::enumeration<ProjectionType>("Projection", editor_camera.camera.type, [&](const ProjectionType&) {
                    Vector2 ext = canvas.get_extent();
                    if (ext.x > 0.0f && ext.y > 0.0f) {
                        editor_camera.update_projection(ext.x / ext.y);
                    }
                });
                ui::ScalarConfig speed_cfg{0.5f, 0.5f, 100.0f, 10.0f};
                ui::number("Fly Speed", editor_camera.move_speed, speed_cfg);
                if (editor_camera.camera.type == ProjectionType::PERSPECTIVE) {
                    ui::ScalarConfig fov_cfg{0.5f, 15.0f, 140.0f, 60.0f};
                    ui::number("FOV", editor_camera.camera.fov, [&]() {
                        Vector2 ext = canvas.get_extent();
                        if (ext.x > 0.0f && ext.y > 0.0f) {
                            editor_camera.update_projection(ext.x / ext.y);
                        }
                    },
                        fov_cfg);
                } else {
                    ui::ScalarConfig ortho_cfg{0.5f, 1.0f, 200.0f, 10.0f};
                    ui::number("Ortho Size", editor_camera.camera.size, [&]() {
                        Vector2 ext = canvas.get_extent();
                        if (ext.x > 0.0f && ext.y > 0.0f) {
                            editor_camera.update_projection(ext.x / ext.y);
                        }
                    },
                        ortho_cfg);
                }
            });
        });

        ui::separator();
        ui::row(ui::Alignment::End, [&]() {
            ui::button("Close", [&]() {
                show_view_settings = false;
                ui::close_modal();
            },
                ui::ButtonRole::Primary);
        });
    });
}

void SceneView::draw_viewport_overlays(AppContext& context)
{
    if (!overlays.show_selection_bounds && !overlays.show_entity_icons) {
        return;
    }

    auto world     = context.services.try_get<World*>();
    auto ams       = context.services.try_get<AssetServer*>();
    auto hierarchy = context.services.try_get<HierarchyView*>();
    if (!world) {
        return;
    }

    Vector2 screen_pos = canvas.get_screen_pos();
    Vector2 extent     = canvas.get_extent();
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        return;
    }

    Camera    cam_comp{};
    Matrix4x4 cam_world_xform(1.0f);
    Entity    active_cam_ent = entt::null;
    if (!resolve_active_camera(context, cam_comp, cam_world_xform, &active_cam_ent)) {
        return;
    }

    Matrix4x4 view_proj = cam_comp.projection * glm::inverse(cam_world_xform);

    // 1. draw 2D projected wireframe bounding boxes around selected entities
    if (overlays.show_selection_bounds) {
        static constexpr int k_edges[12][2] = {
            {0, 1},
            {1, 3},
            {3, 2},
            {2, 0},
            {4, 5},
            {5, 7},
            {7, 6},
            {6, 4},
            {0, 4},
            {1, 5},
            {2, 6},
            {3, 7},
        };
        const Vector4 box_color(1.0f, 0.70f, 0.15f, 0.90f);

        for (Entity entity : get_selected_entities(context)) {
            if (hierarchy && hierarchy->is_entity_hidden(*world, entity)) {
                continue;
            }
            auto tw = world->registry.try_get<TransformWorld>(entity);
            if (!tw) {
                continue;
            }
            Bounds3D      lb         = compute_entity_local_bounds(*world, ams, entity);
            const Vector3 corners[8] = {
                {lb.min.x, lb.min.y, lb.min.z},
                {lb.max.x, lb.min.y, lb.min.z},
                {lb.min.x, lb.max.y, lb.min.z},
                {lb.max.x, lb.max.y, lb.min.z},
                {lb.min.x, lb.min.y, lb.max.z},
                {lb.max.x, lb.min.y, lb.max.z},
                {lb.min.x, lb.max.y, lb.max.z},
                {lb.max.x, lb.max.y, lb.max.z},
            };

            Vector2 projected[8];
            bool    visible[8];
            for (int i = 0; i < 8; ++i) {
                Vector3 wp = Vector3(tw->xform * Vector4(corners[i], 1.0f));
                visible[i] = project_world_to_canvas(view_proj, wp, screen_pos, extent, projected[i]);
            }
            for (const auto& edge : k_edges) {
                if (visible[edge[0]] && visible[edge[1]]) {
                    ui::draw_line(projected[edge[0]], projected[edge[1]], box_color, 1.5f);
                }
            }
        }
    }

    // 2. draw screen-space indicator icons for lights and scene cameras
    if (overlays.show_entity_icons) {
        auto xform_view = world->registry.view<TransformWorld>();
        for (Entity entity : xform_view) {
            if (entity == active_cam_ent) {
                continue;
            }
            if (hierarchy && hierarchy->is_entity_hidden(*world, entity)) {
                continue;
            }
            bool is_cam   = world->registry.any_of<Camera>(entity);
            bool is_light = world->registry.any_of<DirectionalLight, PointLight, SpotLight, Sun>(entity);
            if (!is_cam && !is_light) {
                continue;
            }

            Vector3 wp = Vector3(xform_view.get<TransformWorld>(entity).xform[3]);
            Vector2 sp{};
            if (!project_world_to_canvas(view_proj, wp, screen_pos, extent, sp)) {
                continue;
            }
            if (sp.x < screen_pos.x || sp.x > screen_pos.x + extent.x ||
                sp.y < screen_pos.y || sp.y > screen_pos.y + extent.y) {
                continue;
            }

            Vector4 fill_col   = is_cam ? Vector4(0.30f, 0.70f, 1.0f, 0.85f) : Vector4(1.0f, 0.88f, 0.30f, 0.85f);
            Vector4 border_col = Vector4(0.08f, 0.08f, 0.10f, 0.95f);
            ui::draw_circle(sp, 6.0f, fill_col, true);
            ui::draw_circle(sp, 6.5f, border_col, false, 1.5f);
        }
    }
}

Vector<Entity> SceneView::select_entities_in_rect(AppContext& context, Vector2 rect_min, Vector2 rect_max, bool additive)
{
    Vector<Entity> matched;
    auto           world     = context.services.try_get<World*>();
    auto           selection = context.services.try_get<HierarchyView::Selection*>();
    if (!world || !selection) {
        return matched;
    }

    Vector2 screen_pos = canvas.get_screen_pos();
    Vector2 extent     = canvas.get_extent();
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        return matched;
    }

    Camera    cam_comp{};
    Matrix4x4 cam_world_xform(1.0f);
    Entity    active_cam_ent = entt::null;
    if (!resolve_active_camera(context, cam_comp, cam_world_xform, &active_cam_ent)) {
        return matched;
    }

    Matrix4x4 view_proj = cam_comp.projection * glm::inverse(cam_world_xform);
    Vector2   rmin(std::min(rect_min.x, rect_max.x), std::min(rect_min.y, rect_max.y));
    Vector2   rmax(std::max(rect_min.x, rect_max.x), std::max(rect_min.y, rect_max.y));

    auto hierarchy  = context.services.try_get<HierarchyView*>();
    auto xform_view = world->registry.view<TransformWorld>();
    for (Entity entity : xform_view) {
        if (entity == active_cam_ent || !is_editable_entity(context, entity)) {
            continue;
        }
        if (hierarchy && (hierarchy->is_entity_hidden(*world, entity) || hierarchy->is_entity_locked(*world, entity))) {
            continue;
        }
        if (!world->registry.any_of<Mesh, DirectionalLight, PointLight, SpotLight, Camera>(entity)) {
            continue;
        }

        Vector3 wp = Vector3(xform_view.get<TransformWorld>(entity).xform[3]);
        Vector2 sp{};
        if (!project_world_to_canvas(view_proj, wp, screen_pos, extent, sp)) {
            continue;
        }
        if (sp.x >= rmin.x && sp.x <= rmax.x && sp.y >= rmin.y && sp.y <= rmax.y) {
            matched.push_back(entity);
        }
    }

    if (additive) {
        for (Entity entity : matched) {
            if (!selection->contains(entity)) {
                selection->toggle(entity);
            }
        }
    } else {
        selection->select_many(matched);
    }

    if (!matched.empty()) {
        if (auto hierarchy = context.services.try_get<HierarchyView*>()) {
            hierarchy->reveal_entity(matched.back());
        }
    }

    return matched;
}

void SceneView::handle_shortcuts(AppContext& context)
{
    // shortcuts active when panel is focused or canvas hovered, and NOT in camera capture or text typing
    if (camera_capturing || ui::is_text_input_active()) {
        return;
    }
    if (!canvas.is_hovered() && !ui::is_panel_focused()) {
        return;
    }

    if (ui::is_key_pressed(KeyButton::W)) {
        gizmo_operation = ui::gizmo::Operation::Translate;
    } else if (ui::is_key_pressed(KeyButton::E)) {
        gizmo_operation = ui::gizmo::Operation::Rotate;
    } else if (ui::is_key_pressed(KeyButton::R)) {
        gizmo_operation = ui::gizmo::Operation::Scale;
    } else if (ui::is_key_pressed(KeyButton::Q)) {
        gizmo_mode = (gizmo_mode == ui::gizmo::Mode::Local) ? ui::gizmo::Mode::World : ui::gizmo::Mode::Local;
    } else if (ui::is_key_pressed(KeyButton::F)) {
        (void)focus_camera_on_selection(context);
    }
}

void SceneView::finish_gizmo_drag(AppContext& context)
{
    if (!gizmo_dragging) {
        return;
    }

    auto world = context.services.try_get<World*>();
    auto truth = context.services.try_get<EditorTruth*>();
    if (truth && world && !gizmo_drag_entries.empty()) {
        TruthTransaction tx;
        if (gizmo_drag_entries.size() == 1) {
            String label = "Transform";
            if (world->registry.valid(gizmo_drag_entries[0].entity)) {
                if (auto name_comp = world->registry.try_get<NodeName>(gizmo_drag_entries[0].entity)) {
                    label += " " + name_comp->name;
                }
            }
            tx.label = std::move(label);
        } else {
            tx.label = "Transform " + std::to_string(gizmo_drag_entries.size()) + " Entities";
        }

        for (auto& entry : gizmo_drag_entries) {
            if (entry.entity != entt::null && world->registry.valid(entry.entity)) {
                tx.ops.push_back(TruthOp{
                    .kind   = TruthOpKind::MODIFY_ENTITY,
                    .before = std::move(entry.before),
                    .after  = truth->capture_entity(*world, entry.entity),
                });
            }
        }
        if (!tx.ops.empty()) {
            truth->commit(std::move(tx));
        }
    }

    gizmo_dragging = false;
    gizmo_drag_entries.clear();
}

void SceneView::handle_gizmo(AppContext& context)
{
    gizmo_drawn = false;

    auto world     = context.services.try_get<World*>();
    auto selection = context.services.try_get<HierarchyView::Selection*>();
    auto scene_mgr = context.services.try_get<SceneManager*>();
    auto truth     = context.services.try_get<EditorTruth*>();
    if (!world || !selection) {
        finish_gizmo_drag(context);
        return;
    }

    ui::gizmo::begin_frame();

    auto           hierarchy         = context.services.try_get<HierarchyView*>();
    Vector<Entity> selected_entities = filter_top_level_entities(*world, get_selected_entities(context));
    Vector<Entity> transform_targets;
    transform_targets.reserve(selected_entities.size());
    for (Entity e : selected_entities) {
        if (hierarchy && (hierarchy->is_entity_hidden(*world, e) || hierarchy->is_entity_locked(*world, e))) {
            continue;
        }
        if (world->registry.any_of<TransformWorld>(e) && world->registry.any_of<TransformLocal>(e)) {
            transform_targets.push_back(e);
        }
    }

    if (transform_targets.empty()) {
        finish_gizmo_drag(context);
        return;
    }

    Camera    cam_comp{};
    Matrix4x4 cam_world_xform(1.0f);
    if (!resolve_active_camera(context, cam_comp, cam_world_xform)) {
        finish_gizmo_drag(context);
        return;
    }

    Vector2 screen_pos = canvas.get_screen_pos();
    Vector2 extent     = canvas.get_extent();
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        finish_gizmo_drag(context);
        return;
    }

    if (gizmo_dragging) {
        bool selection_changed = (gizmo_drag_entries.size() != transform_targets.size());
        if (!selection_changed) {
            for (usize i = 0; i < transform_targets.size(); ++i) {
                if (gizmo_drag_entries[i].entity != transform_targets[i]) {
                    selection_changed = true;
                    break;
                }
            }
        }
        if (selection_changed) {
            finish_gizmo_drag(context);
        }
    }

    ui::gizmo::set_drawlist(nullptr);
    ui::gizmo::set_rect(screen_pos, extent);
    ui::gizmo::set_orthographic(cam_comp.type == ProjectionType::ORTHOGRAPHIC);

    Matrix4x4 view_matrix = glm::inverse(cam_world_xform);
    Matrix4x4 proj_matrix = cam_comp.projection;

    // use primary entity transform for single selection, or centroid-anchored pivot for multi-selection
    Matrix4x4 gizmo_xform(1.0f);
    if (transform_targets.size() == 1) {
        gizmo_xform = world->registry.get<TransformWorld>(transform_targets[0]).xform;
    } else {
        Vector3 centroid(0.0f);
        for (Entity e : transform_targets) {
            centroid += Vector3(world->registry.get<TransformWorld>(e).xform[3]);
        }
        centroid /= static_cast<float>(transform_targets.size());
        gizmo_xform[3] = Vector4(centroid, 1.0f);
    }

    const float* snap_ptr       = nullptr;
    float        snap_values[3] = {0.0f, 0.0f, 0.0f};
    if (is_snap_effective()) {
        if (gizmo_operation == ui::gizmo::Operation::Translate) {
            snap_values[0] = gizmo_snap.translation_snap.x;
            snap_values[1] = gizmo_snap.translation_snap.y;
            snap_values[2] = gizmo_snap.translation_snap.z;
            snap_ptr       = snap_values;
        } else if (gizmo_operation == ui::gizmo::Operation::Rotate) {
            snap_values[0] = gizmo_snap.rotation_snap;
            snap_ptr       = snap_values;
        } else if (gizmo_operation == ui::gizmo::Operation::Scale) {
            snap_values[0] = gizmo_snap.scale_snap;
            snap_ptr       = snap_values;
        }
    }

    gizmo_drawn = true;

    Matrix4x4 delta_xform(1.0f);
    bool      manipulated = ui::gizmo::manipulate(
        view_matrix,
        proj_matrix,
        gizmo_operation,
        gizmo_mode,
        gizmo_xform,
        &delta_xform,
        snap_ptr);

    if (manipulated && ui::gizmo::is_using()) {
        if (!gizmo_dragging) {
            gizmo_drag_entries.clear();
            if (truth) {
                gizmo_drag_entries.reserve(transform_targets.size());
                for (Entity e : transform_targets) {
                    gizmo_drag_entries.push_back(GizmoDragSnapshot{
                        .entity = e,
                        .before = truth->capture_entity(*world, e),
                    });
                }
            }
            gizmo_dragging = true;
        }

        for (usize i = 0; i < transform_targets.size(); ++i) {
            Entity    e               = transform_targets[i];
            auto&     world_transform = world->registry.get<TransformWorld>(e);
            auto&     local_transform = world->registry.get<TransformLocal>(e);
            Matrix4x4 new_world       = (transform_targets.size() == 1) ? gizmo_xform : (delta_xform * world_transform.xform);

            auto parent_comp = world->registry.try_get<Parent>(e);
            if (parent_comp && parent_comp->node.entity != entt::null && world->registry.valid(parent_comp->node.entity)) {
                auto&     parent_world = world->registry.get<TransformWorld>(parent_comp->node);
                Matrix4x4 inv_parent   = glm::inverse(parent_world.xform);
                Matrix4x4 local_mat    = inv_parent * new_world;
                decompose_transform(local_mat, local_transform.position, local_transform.rotation, local_transform.scale);
            } else {
                decompose_transform(new_world, local_transform.position, local_transform.rotation, local_transform.scale);
            }

            world_transform.xform = new_world;
            local_transform.flags.set(TransformFlag::LOCAL_DIRTY);
        }

        if (scene_mgr) {
            scene_mgr->set_dirty(true);
        }
    } else if (gizmo_dragging && !ui::gizmo::is_using()) {
        finish_gizmo_drag(context);
    }
}

void SceneView::pick_entity_at_screen_pos(AppContext& context, Vector2 screen_point)
{
    auto world     = context.services.try_get<World*>();
    auto selection = context.services.try_get<HierarchyView::Selection*>();
    auto ams       = context.services.try_get<AssetServer*>();
    if (!world || !selection) {
        return;
    }

    Camera    cam_comp{};
    Matrix4x4 cam_world_xform(1.0f);
    Entity    cam_entity = entt::null;
    if (!resolve_active_camera(context, cam_comp, cam_world_xform, &cam_entity)) {
        return;
    }

    Vector2 screen_pos = canvas.get_screen_pos();
    Vector2 extent     = canvas.get_extent();
    if (extent.x <= 0.0f || extent.y <= 0.0f) {
        return;
    }

    float rel_x = screen_point.x - screen_pos.x;
    float rel_y = screen_point.y - screen_pos.y;
    if (rel_x < 0.0f || rel_x > extent.x || rel_y < 0.0f || rel_y > extent.y) {
        return;
    }

    float ndc_x = (rel_x / extent.x) * 2.0f - 1.0f;
    float ndc_y = 1.0f - (rel_y / extent.y) * 2.0f;

    Matrix4x4 view_matrix = glm::inverse(cam_world_xform);
    Matrix4x4 inv_vp      = glm::inverse(cam_comp.projection * view_matrix);

    Vector4 p_near_h = inv_vp * Vector4(ndc_x, ndc_y, 0.0f, 1.0f);
    if (std::abs(p_near_h.w) < 1e-6f) return;
    Vector3 p_near = Vector3(p_near_h) / p_near_h.w;

    Vector4 p_far_h = inv_vp * Vector4(ndc_x, ndc_y, 1.0f, 1.0f);
    if (std::abs(p_far_h.w) < 1e-6f) return;
    Vector3 p_far = Vector3(p_far_h) / p_far_h.w;

    Vector3 ray_origin = (cam_comp.type == ProjectionType::PERSPECTIVE) ? Vector3(cam_world_xform[3]) : p_near;
    Vector3 ray_dir    = glm::normalize(p_far - ray_origin);
    Ray3D   ray(ray_origin, ray_dir);

    float  closest_dist = std::numeric_limits<float>::max();
    Entity hit_entity   = entt::null;

    auto hierarchy  = context.services.try_get<HierarchyView*>();
    auto xform_view = world->registry.view<TransformWorld>();
    for (auto entity : xform_view) {
        if (cam_entity != entt::null && entity == cam_entity) {
            continue;
        }
        if (hierarchy && (hierarchy->is_entity_hidden(*world, entity) || hierarchy->is_entity_locked(*world, entity))) {
            continue;
        }

        auto& tw = xform_view.get<TransformWorld>(entity);

        Bounds3D local_box;
        bool     has_bounds = false;

        if (world->registry.any_of<Mesh>(entity)) {
            auto&                mesh_comp = world->registry.get<Mesh>(entity);
            const MeshAsset*     asset     = nullptr;
            Ref<const MeshAsset> asset_pin;
            if (const auto proc = find_procedural_mesh(mesh_comp.mesh.guid)) {
                asset = proc;
            } else if (ams) {
                asset_pin = ams->get_asset(mesh_comp.mesh);
                if (!asset_pin && mesh_comp.mesh.valid()) {
                    (void)ams->load_asset<MeshAsset>(mesh_comp.mesh.guid);
                    asset_pin = ams->get_asset(mesh_comp.mesh);
                }
                asset = asset_pin.get();
            }

            if (asset) {
                local_box       = Bounds3D(asset->min_bounds, asset->max_bounds);
                Vector3 extents = local_box.max - local_box.min;
                if (extents.x > 1e-4f || extents.y > 1e-4f || extents.z > 1e-4f) {
                    has_bounds = true;
                }
            }
            if (!has_bounds) {
                local_box  = Bounds3D(Vector3(-0.5f), Vector3(0.5f));
                has_bounds = true;
            }
        } else if (world->registry.any_of<DirectionalLight, PointLight, SpotLight, Camera>(entity)) {
            local_box  = Bounds3D(Vector3(-0.3f), Vector3(0.3f));
            has_bounds = true;
        }

        if (!has_bounds) {
            continue;
        }

        Matrix4x4 inv_model       = glm::inverse(tw.xform);
        Vector3   local_origin    = Vector3(inv_model * Vector4(ray.origin, 1.0f));
        Vector3   local_direction = Vector3(inv_model * Vector4(ray.direction, 0.0f));

        Ray3D local_ray(local_origin, local_direction);
        float t_min = 0.0f, t_max = 0.0f;
        if (intersects(local_ray, local_box, t_min, t_max)) {
            float   t          = (t_min >= 0.0f) ? t_min : t_max;
            Vector3 local_hit  = local_origin + t * local_direction;
            Vector3 world_hit  = Vector3(tw.xform * Vector4(local_hit, 1.0f));
            float   world_dist = glm::dot(world_hit - ray.origin, ray.direction);
            if (world_dist >= 0.0f && world_dist < closest_dist) {
                closest_dist = world_dist;
                hit_entity   = entity;
            }
        }
    }

    if (hit_entity != entt::null) {
        if (ui::is_key_down(KeyButton::CTRL)) {
            selection->toggle(hit_entity);
        } else {
            selection->select_only(hit_entity);
        }
        if (auto hierarchy = context.services.try_get<HierarchyView*>()) {
            hierarchy->reveal_entity(hit_entity);
        }
    } else if (!ui::is_key_down(KeyButton::CTRL)) {
        selection->clear();
    }
}

void SceneView::handle_picking(AppContext& context)
{
    if (is_gizmo_captured() || overlay_locked || viewport_dragging || camera_capturing) {
        marquee_pressed = false;
        marquee_active  = false;
        return;
    }

    Vector2 mouse_pos = ui::get_mouse_pos();

    if (!marquee_pressed) {
        if (canvas.is_hovered() && ui::is_mouse_clicked(MouseButton::LEFT)) {
            marquee_pressed = true;
            marquee_active  = false;
            marquee_start   = mouse_pos;
        }
        return;
    }

    Vector2 screen_pos = canvas.get_screen_pos();
    Vector2 extent     = canvas.get_extent();
    Vector2 canvas_max = screen_pos + extent;

    if (ui::is_mouse_down(MouseButton::LEFT)) {
        if (!marquee_active && glm::length(mouse_pos - marquee_start) >= 4.0f) {
            marquee_active = true;
        }
        if (marquee_active) {
            Vector2 rmin(
                std::clamp(std::min(marquee_start.x, mouse_pos.x), screen_pos.x, canvas_max.x),
                std::clamp(std::min(marquee_start.y, mouse_pos.y), screen_pos.y, canvas_max.y));
            Vector2 rmax(
                std::clamp(std::max(marquee_start.x, mouse_pos.x), screen_pos.x, canvas_max.x),
                std::clamp(std::max(marquee_start.y, mouse_pos.y), screen_pos.y, canvas_max.y));
            ui::draw_selection_rect(rmin, rmax);
        }
        return;
    }

    // LMB released: commit marquee box selection if dragged, otherwise single-click ray pick
    if (marquee_active) {
        Vector2 rmin(
            std::clamp(std::min(marquee_start.x, mouse_pos.x), screen_pos.x, canvas_max.x),
            std::clamp(std::min(marquee_start.y, mouse_pos.y), screen_pos.y, canvas_max.y));
        Vector2 rmax(
            std::clamp(std::max(marquee_start.x, mouse_pos.x), screen_pos.x, canvas_max.x),
            std::clamp(std::max(marquee_start.y, mouse_pos.y), screen_pos.y, canvas_max.y));
        (void)select_entities_in_rect(context, rmin, rmax, ui::is_key_down(KeyButton::CTRL));
    } else {
        pick_entity_at_screen_pos(context, mouse_pos);
    }

    marquee_pressed = false;
    marquee_active  = false;
}

void SceneView::update(AppContext& context)
{
    in_update_pass = true;

    if (auto world = context.services.try_get<World*>()) {
        if (auto tree = context.services.try_get<SceneTree*>()) {
            if (pending_camera_sync) {
                tree->update();
            }
        }
        sync_editor_camera_from_scene(*world);
    }

    auto  vis    = context.services.try_get<EditorPanelVisibility*>();
    bool* p_open = vis ? &vis->show_scene : nullptr;
    if (p_open && !*p_open) {
        finish_gizmo_drag(context);
        in_update_pass = false;
        return;
    }

    ui::workspace::dock_default(LYRA_SCENE_WINDOW_NAME, ui::Area::Main);

    ui::panel(LYRA_SCENE_WINDOW_NAME, p_open, [&]() {
        auto            scripting = context.services.try_get<ScriptLayer*>();
        SimulationState sim_state = scripting ? scripting->get_simulation_state() : SimulationState::EDIT;
        bool            playing   = (sim_state == SimulationState::PLAY);

        render_toolbar(context, playing);
        render_camera_picker_modal(context);
        render_viewport_settings_modal(context);
        handle_shortcuts(context);

        canvas.update(context);
        canvas.display();

        // screen-space selection bounds & light/camera overlays
        draw_viewport_overlays(context);

        // gizmo rendering & interaction
        handle_gizmo(context);

        // raycasting & marquee box selection
        handle_picking(context);

        ui::drag_drop_target("LYRA_ASSET_MODEL", [&](const void* data, usize) {
            auto path_cstr = static_cast<CString>(data);
            (void)spawn_model_asset(context, path_cstr);
        });

        ui::drag_drop_target("LYRA_ASSET_SCENE", [&](const void* data, usize) {
            auto path_cstr = static_cast<CString>(data);
            (void)open_scene_with_confirm(context, Path(path_cstr));
        });

        bool canvas_hover = canvas.is_hovered();
        auto window       = context.try_service<Window>();

        // query mouse button state for active tool drag lock and camera look capture
        bool lmb_down = window ? window->get_input_state().is_mouse_down(MouseButton::LEFT) : false;
        bool rmb_down = window ? window->get_input_state().is_mouse_down(MouseButton::RIGHT) : false;
        bool mmb_down = window ? window->get_input_state().is_mouse_down(MouseButton::MIDDLE) : false;

        // nav_mouse_down only for navigation buttons (LMB is reserved for selection and gizmos)
        bool nav_mouse_down = rmb_down || mmb_down;

        // active tool interaction lock:
        // lock initiates if gizmo reports active use, or if hovered on canvas and LMB is held
        if (is_gizmo_using() || (canvas_hover && is_gizmo_hovered() && lmb_down)) {
            overlay_locked = true;
        }
        if (!lmb_down) {
            overlay_locked = false;
        }

        bool overlay_active = is_overlay_interacting();

        // viewport mouse drag capture:
        // retains mouse navigation across the desktop until navigation mouse buttons are released
        if (!overlay_active && canvas_hover && nav_mouse_down) {
            viewport_dragging = true;
        }
        if (!nav_mouse_down) {
            viewport_dragging = false;
        }

        // viewport camera look capture & cursor locking:
        // begins when RMB is pressed over canvas and not interacting with overlay tools
        if (window) {
            if (!camera_capturing) {
                if (canvas_hover && !overlay_active && rmb_down) {
                    camera_capturing    = true;
                    captured_cursor_pos = window->get_cursor_pos();
                    window->set_cursor_mode(CursorMode::LOCKED);
                }
            } else {
                // while capturing, keep camera look active until RMB is released
                if (!rmb_down) {
                    camera_capturing = false;
                    window->set_cursor_mode(CursorMode::NORMAL);
                    window->set_cursor_pos(captured_cursor_pos.x, captured_cursor_pos.y);
                }
            }
        }

        // mouse navigation is active when mouse is over canvas and not consumed by overlay/gizmo,
        // or during active viewport drag / camera look capture
        mouse_nav_active = (canvas_hover && !overlay_active) || viewport_dragging || camera_capturing;

        // keyboard navigation is active only during active camera look capture or when playing
        keyboard_nav_active = camera_capturing || playing;

        viewport_active = mouse_nav_active || keyboard_nav_active;

        // update dedicated editor camera from viewport input (never mutates scene Camera entities)
        update_editor_camera(context, mmb_down);
    });

    in_update_pass = false;
}

void SceneView::render_default(GPUCommandBuffer command)
{
    auto backbuffer = get_backbuffer();
    command.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
}
