#include <doctest/doctest.h>

#include "Panels/SceneView.h"

using namespace lyra;

TEST_CASE("editor::scene_view" * doctest::description("Editor SceneView input queries and gizmo state"))
{
    SceneView view;

    SUBCASE("Default input provider and gizmo state")
    {
        CHECK_FALSE(view.is_canvas_hovered());
        CHECK_FALSE(view.is_overlay_interacting());
        CHECK_FALSE(view.is_overlay_locked());
        CHECK_FALSE(view.is_mouse_nav_active());
        CHECK_FALSE(view.is_keyboard_nav_active());
        CHECK_FALSE(view.is_viewport_active());
        CHECK_FALSE(view.is_viewport_dragging());
        CHECK_FALSE(view.is_camera_capturing());
        CHECK_FALSE(view.is_gizmo_hovered());
        CHECK_FALSE(view.is_gizmo_using());
        CHECK_FALSE(view.is_gizmo_captured());

        CHECK_EQ(view.get_gizmo_operation(), ui::gizmo::Operation::Translate);
        CHECK_EQ(view.get_gizmo_mode(), ui::gizmo::Mode::Local);
    }

    SUBCASE("Gizmo capture queries propagate to overlay interaction")
    {
        bool hovered = false;
        bool using_g = false;

        view.set_gizmo_hover_query([&hovered]() {
            return hovered;
        });
        view.set_gizmo_using_query([&using_g]() {
            return using_g;
        });

        CHECK_FALSE(view.is_gizmo_captured());
        CHECK_FALSE(view.is_overlay_interacting());

        hovered = true;
        CHECK(view.is_gizmo_hovered());
        CHECK(view.is_gizmo_captured());
        CHECK(view.is_overlay_interacting());

        hovered = false;
        using_g = true;
        CHECK(view.is_gizmo_using());
        CHECK(view.is_gizmo_captured());
        CHECK(view.is_overlay_interacting());

        view.clear_gizmo_capture_query();
        CHECK_FALSE(view.is_gizmo_hovered());
        CHECK_FALSE(view.is_gizmo_using());
        CHECK_FALSE(view.is_gizmo_captured());
    }

    SUBCASE("Gizmo operation and mode setters")
    {
        view.set_gizmo_operation(ui::gizmo::Operation::Rotate);
        view.set_gizmo_mode(ui::gizmo::Mode::World);

        CHECK_EQ(view.get_gizmo_operation(), ui::gizmo::Operation::Rotate);
        CHECK_EQ(view.get_gizmo_mode(), ui::gizmo::Mode::World);
    }
}
