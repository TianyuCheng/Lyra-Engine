#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_LIGHT_H
#define LYRA_ENGINE_RENDERING_RENDER_LIGHT_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    /**
     * @brief light type for extracted scene lights.
     */
    enum struct RenderLightType : uint
    {
        DIRECTIONAL = 0,
        POINT       = 1,
        SPOT        = 2,
    };

    /**
     * @brief flat description of an extracted analytical light.
     */
    struct RenderLight
    {
        Vector3         position         = Vector3(0.0f);
        Vector3         direction        = Vector3(0.0f, -1.0f, 0.0f);
        Vector3         color            = Vector3(1.0f);
        float           intensity        = 100.0f;
        float           range            = 20.0f;
        float           spot_inner_angle = 0.0f;
        float           spot_outer_angle = 0.785398f; // pi / 4
        float           angular_radius   = 0.004675f;
        float           halo_size        = 10.0f;
        float           halo_falloff     = 80.0f;
        float           limb_darkening   = 0.6f;
        RenderLightType type             = RenderLightType::POINT;
        bool            cast_shadows     = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_LIGHT_H
