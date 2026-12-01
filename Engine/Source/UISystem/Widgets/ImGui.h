#pragma once

#ifndef LYRA_ENGINE_UISYSTEM_WIDGETS_IMGUI_H
#define LYRA_ENGINE_UISYSTEM_WIDGETS_IMGUI_H

#include <imgui.h>
#include <imgui_internal.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Macros.h>

namespace lyra::ui::imgui
{
    // convert lyra vector types to imgui types
    FORCE_INLINE ImVec2 to_imvec2(const Vector2& v)
    {
        return ImVec2(v.x, v.y);
    }

    FORCE_INLINE Vector2 to_vector2(const ImVec2& v)
    {
        return Vector2(v.x, v.y);
    }

    FORCE_INLINE ImVec4 to_imvec4(const Vector4& v)
    {
        return ImVec4(v.x, v.y, v.z, v.w);
    }

    FORCE_INLINE Vector4 to_vector4(const ImVec4& v)
    {
        return Vector4(v.x, v.y, v.z, v.w);
    }

} // namespace lyra::ui::imgui

#endif // LYRA_ENGINE_UISYSTEM_WIDGETS_IMGUI_H
