#pragma once

#ifndef LYRA_MODULES_RENDERING_PATHTRACER_TYPES_H
#define LYRA_MODULES_RENDERING_PATHTRACER_TYPES_H

#include <Lyra/Utilities/Math.h>

namespace lyra
{
    /**
     * @brief Vertex layout for ray tracing and path tracing passes.
     */
    struct PathTracerVertex
    {
        Vector3 position;
        Vector3 normal;
        Vector3 color;
        Vector3 emission;
    };

    /**
     * @brief Emissive triangle record for Next-Event Estimation (NEE) area light sampling.
     */
    struct EmissiveTriangle
    {
        Vector3 p0;
        Vector3 p1;
        Vector3 p2;
        Vector3 normal;
        Vector3 emission;
        float   area = 0.0f;
    };

} // namespace lyra

#endif // LYRA_MODULES_RENDERING_PATHTRACER_TYPES_H
