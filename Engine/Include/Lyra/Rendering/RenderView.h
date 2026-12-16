#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_VIEW_H
#define LYRA_ENGINE_RENDERING_RENDER_VIEW_H

#include <compare>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Opaque handle identifying a persistent render view and its temporal state.
     */
    struct RenderViewID
    {
        ulong value = 0;

        bool valid() const { return value != 0; }
        bool operator==(const RenderViewID&) const  = default;
        auto operator<=>(const RenderViewID&) const = default;
    };

    /**
     * @brief Validity status of an extracted RenderView for the current frame.
     */
    enum struct RenderViewStatus : ubyte
    {
        INVALID = 0, ///< Not yet extracted or destroyed.
        VALID,       ///< Extracted from an active camera with non-zero extent.
        NO_CAMERA,   ///< No active/valid camera was found for this view.
        SUSPENDED,   ///< Viewport extent is zero or rendering is suspended.
    };

    /**
     * @brief extracted view and camera parameters for a single render target or eye.
     */
    struct RenderView
    {
        RenderViewID     view_id = {};
        RenderViewStatus status  = RenderViewStatus::INVALID;

        Matrix4x4 view                       = Matrix4x4(1.0f);
        Matrix4x4 projection                 = Matrix4x4(1.0f);
        Matrix4x4 view_projection            = Matrix4x4(1.0f);
        Matrix4x4 inv_view                   = Matrix4x4(1.0f);
        Matrix4x4 inv_projection             = Matrix4x4(1.0f);
        Matrix4x4 inv_view_projection        = Matrix4x4(1.0f);
        Matrix4x4 unjittered_view_projection = Matrix4x4(1.0f);
        Matrix4x4 prev_view_projection       = Matrix4x4(1.0f);

        Vector3     camera_position = Vector3(0.0f);
        Vector2     jitter_offset   = Vector2(0.0f);
        GPUExtent2D render_extent   = {1280, 720};
        uint        frame_index     = 0;
        float       near_plane      = 0.1f;
        float       far_plane       = 1000.0f;
        float       fov             = 60.0f;
        float       exposure_scale  = 1.0f / (1.2f * 8192.0f); // default EV100 ~ 13.0 (daylight exterior)
        float       ev100           = 13.0f;

        Array<Vector4, 6> frustum_planes = {};

        bool is_valid() const { return status == RenderViewStatus::VALID; }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_VIEW_H
