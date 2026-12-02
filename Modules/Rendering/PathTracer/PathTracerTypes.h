#pragma once

#ifndef LYRA_MODULES_RENDERING_PATHTRACER_TYPES_H
#define LYRA_MODULES_RENDERING_PATHTRACER_TYPES_H

#include <bit>
#include <Lyra/Utilities/Math.h>

namespace lyra
{
    /**
     * @brief Vertex layout for ray tracing and path tracing passes (64 bytes, float4-packed for cross-API parity).
     */
    struct alignas(16) PathTracerVertex
    {
        Vector4 position_mat = Vector4(0.0f); // xyz = position, w = bit_cast<float>(material_id)
        Vector4 normal_pad   = Vector4(0.0f); // xyz = normal
        Vector4 color_pad    = Vector4(0.0f); // xyz = color
        Vector4 emission_pad = Vector4(0.0f); // xyz = emission

        PathTracerVertex() = default;
        PathTracerVertex(
            const Vector3& p,
            const Vector3& n,
            const Vector3& c,
            const Vector3& e,
            uint           mat_id = 0)
            : position_mat(p, std::bit_cast<float>(mat_id)), normal_pad(n, 0.0f), color_pad(c, 0.0f), emission_pad(e, 0.0f)
        {
        }
    };
    static_assert(sizeof(PathTracerVertex) == 64, "PathTracerVertex must be 64 bytes");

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
