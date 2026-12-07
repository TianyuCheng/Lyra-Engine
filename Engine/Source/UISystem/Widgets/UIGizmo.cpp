#include "ImGui.h"
#include <ImGuizmo.h>
#include <glm/gtc/type_ptr.hpp>
#include <Lyra/UISystem/Widgets/UIGizmo.h>

using namespace lyra;

void ui::gizmo::begin_frame()
{
    ImGuizmo::BeginFrame();
}

void ui::gizmo::set_enabled(bool enabled)
{
    ImGuizmo::Enable(enabled);
}

bool ui::gizmo::is_over()
{
    return ImGuizmo::IsOver();
}

bool ui::gizmo::is_using()
{
    return ImGuizmo::IsUsing();
}

void ui::gizmo::set_orthographic(bool is_orthographic)
{
    ImGuizmo::SetOrthographic(is_orthographic);
}

void ui::gizmo::set_rect(const Vector2& screen_pos, const Vector2& extent)
{
    ImGuizmo::SetRect(screen_pos.x, screen_pos.y, extent.x, extent.y);
}

void ui::gizmo::set_drawlist(void* drawlist)
{
    ImGuizmo::SetDrawlist(static_cast<ImDrawList*>(drawlist));
}

static ImGuizmo::OPERATION to_imguizmo_operation(ui::gizmo::Operation operation)
{
    uint32_t flags = static_cast<uint32_t>(operation);
    uint32_t out   = 0;

    auto map_bit = [&](ui::gizmo::Operation op, ImGuizmo::OPERATION im_op) {
        if ((flags & static_cast<uint32_t>(op)) != 0) {
            out |= static_cast<uint32_t>(im_op);
        }
    };

    map_bit(ui::gizmo::Operation::TranslateX, ImGuizmo::TRANSLATE_X);
    map_bit(ui::gizmo::Operation::TranslateY, ImGuizmo::TRANSLATE_Y);
    map_bit(ui::gizmo::Operation::TranslateZ, ImGuizmo::TRANSLATE_Z);
    map_bit(ui::gizmo::Operation::RotateX, ImGuizmo::ROTATE_X);
    map_bit(ui::gizmo::Operation::RotateY, ImGuizmo::ROTATE_Y);
    map_bit(ui::gizmo::Operation::RotateZ, ImGuizmo::ROTATE_Z);
    map_bit(ui::gizmo::Operation::RotateScreen, ImGuizmo::ROTATE_SCREEN);
    map_bit(ui::gizmo::Operation::ScaleX, ImGuizmo::SCALE_X);
    map_bit(ui::gizmo::Operation::ScaleY, ImGuizmo::SCALE_Y);
    map_bit(ui::gizmo::Operation::ScaleZ, ImGuizmo::SCALE_Z);
    map_bit(ui::gizmo::Operation::Bounds, ImGuizmo::BOUNDS);
    map_bit(ui::gizmo::Operation::ScaleUniform, ImGuizmo::SCALEU);

    return static_cast<ImGuizmo::OPERATION>(out);
}

static ImGuizmo::MODE to_imguizmo_mode(ui::gizmo::Mode mode)
{
    switch (mode) {
        case ui::gizmo::Mode::Local:
            return ImGuizmo::LOCAL;
        case ui::gizmo::Mode::World:
            return ImGuizmo::WORLD;
    }
    return ImGuizmo::LOCAL;
}

bool ui::gizmo::manipulate(
    const Matrix4x4& view,
    const Matrix4x4& projection,
    Operation        operation,
    Mode             mode,
    Matrix4x4&       matrix,
    Matrix4x4*       delta_matrix,
    const float*     snap)
{
    auto im_op   = to_imguizmo_operation(operation);
    auto im_mode = to_imguizmo_mode(mode);

    return ImGuizmo::Manipulate(
        glm::value_ptr(view),
        glm::value_ptr(projection),
        im_op,
        im_mode,
        glm::value_ptr(matrix),
        delta_matrix ? glm::value_ptr(*delta_matrix) : nullptr,
        snap);
}

void ui::gizmo::decompose(
    const Matrix4x4& matrix,
    Vector3&         out_translation,
    Vector3&         out_rotation_euler,
    Vector3&         out_scale)
{
    ImGuizmo::DecomposeMatrixToComponents(
        glm::value_ptr(matrix),
        glm::value_ptr(out_translation),
        glm::value_ptr(out_rotation_euler),
        glm::value_ptr(out_scale));
}

void ui::gizmo::recompose(
    const Vector3& translation,
    const Vector3& rotation_euler,
    const Vector3& scale,
    Matrix4x4&     out_matrix)
{
    ImGuizmo::RecomposeMatrixFromComponents(
        glm::value_ptr(translation),
        glm::value_ptr(rotation_euler),
        glm::value_ptr(scale),
        glm::value_ptr(out_matrix));
}
