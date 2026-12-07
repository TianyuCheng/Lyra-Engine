#pragma once

#ifndef LYRA_ENGINE_COMPONENTS_VOLUME_MEDIUM_H
#define LYRA_ENGINE_COMPONENTS_VOLUME_MEDIUM_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Math.h>

namespace lyra
{
    /**
     * @brief Geometric domain shape for a participating medium volume.
     */
    enum struct VolumeShape : uint
    {
        GLOBAL = 0, ///< Unbounded world-space exponential height fog.
        BOX    = 1, ///< Oriented bounding box defined by entity transform and half-extents.
        SPHERE = 2, ///< Ellipsoid/sphere defined by entity transform and radius (extents.x).
    };

    /**
     * @brief ECS Component declaring a participating medium (fog, smoke, mist) in the scene.
     *
     * Consumed uniformly by real-time froxel volumetric fog and PathTracer delta tracking.
     */
    struct [[lyra::component("Volume Medium", category = "Rendering", icon = "LYRA_ICON_CLOUD")]] VolumeMedium
    {
        [[lyra::label("Shape")]]
        VolumeShape shape = VolumeShape::GLOBAL;

        [[lyra::speed(0.1f), lyra::range(0.01f, 1000.0f), lyra::label("Extents / Radius (m)")]]
        Vector3 extents = Vector3(5.0f, 5.0f, 5.0f); // half-extents for BOX; extents.x = radius for SPHERE

        [[lyra::label("Albedo")]]
        Vector3 albedo = Vector3(0.85f, 0.88f, 0.92f); // single-scattering albedo (sigma_s / sigma_t)

        [[lyra::speed(0.005f), lyra::range(0.0f, 10.0f), lyra::label("Density (sigma_t)")]]
        float density = 0.02f; // extinction coefficient in m^-1

        [[lyra::speed(0.01f), lyra::range(-0.99f, 0.99f), lyra::label("Anisotropy (g)")]]
        float anisotropy = 0.3f; // Henyey-Greenstein phase asymmetry

        [[lyra::label("Emission")]]
        Vector3 emission = Vector3(0.0f); // volumetric self-emission (radiance)

        [[lyra::speed(0.01f), lyra::range(0.0f, 5.0f), lyra::label("Height Falloff")]]
        float height_falloff = 0.1f; // exponential height decay for GLOBAL fog

        [[lyra::speed(0.1f), lyra::label("Base Height (m)")]]
        float base_height = 0.0f; // reference Y altitude for GLOBAL fog

        [[lyra::speed(0.01f), lyra::range(0.0f, 1.0f), lyra::label("Edge Falloff")]]
        float edge_falloff = 0.25f; // boundary feathering fraction for BOX / SPHERE
    };

} // namespace lyra

#endif // LYRA_ENGINE_COMPONENTS_VOLUME_MEDIUM_H
