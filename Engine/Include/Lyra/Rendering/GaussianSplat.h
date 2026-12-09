#pragma once

#ifndef LYRA_ENGINE_RENDERING_GAUSSIAN_SPLAT_H
#define LYRA_ENGINE_RENDERING_GAUSSIAN_SPLAT_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Rendering/Geometry.h>

namespace lyra
{
    /**
     * @brief Maximum supported Spherical Harmonics degree for 3D Gaussian Splatting.
     */
    static constexpr uint GAUSSIAN_SPLAT_MAX_SH_DEGREE = 3u;

    /**
     * @brief Core per-splat GPU record (64 bytes, 16-byte aligned).
     *
     * Mirrors `GPUGaussianSplat` in `Common/GaussianSplat.slang`. Higher-order
     * Spherical Harmonics (degrees 1..3) are stored in an optional auxiliary
     * `StructuredBuffer<float4>` so degree-0 splats incur zero extra memory cost.
     */
    struct alignas(16) GPUGaussianSplat
    {
        Vector4 position_radius = Vector4(0.0f);                   ///< xyz = local/world position, w = 3-sigma bounding radius
        Vector4 scale_opacity   = Vector4(1.0f);                   ///< xyz = linear scale (sx, sy, sz), w = linear opacity [0, 1]
        Vector4 rotation        = Vector4(0.0f, 0.0f, 0.0f, 1.0f); ///< xyzw = unit quaternion
        Vector4 sh0_flags       = Vector4(0.0f);                   ///< xyz = SH0 DC color coefficients, w = packed flags/reserved
    };
    static_assert(sizeof(GPUGaussianSplat) == 64, "GPUGaussianSplat must be 64 bytes");

    /**
     * @brief Return the number of RGB float3 coefficients per splat beyond SH0.
     * @param sh_degree Spherical harmonics degree (0..3).
     * @return Number of RGB triplets in the auxiliary SH rest buffer (0, 3, 8, or 15).
     */
    constexpr uint get_gaussian_sh_rest_coeff_count(uint sh_degree) noexcept
    {
        switch (sh_degree) {
            case 1u:
                return 3u;
            case 2u:
                return 8u;
            case 3u:
                return 15u;
            default:
                return 0u;
        }
    }

    /**
     * @brief Compute packed float4 stride per splat in the auxiliary SH rest buffer.
     * @param sh_degree Spherical harmonics degree (0..3).
     * @return Number of float4 elements per splat (ceil(coeffs * 3 / 4)).
     */
    constexpr uint get_gaussian_sh_rest_float4_stride(uint sh_degree) noexcept
    {
        const uint coeffs = get_gaussian_sh_rest_coeff_count(sh_degree);
        return (coeffs * 3u + 3u) / 4u;
    }

    /**
     * @brief GPU buffer slice bundle representing an uploaded 3DGS splat cloud.
     */
    struct GaussianSplatGeometry
    {
        BufferSlice splats;          ///< StructuredBuffer<GPUGaussianSplat> slice.
        BufferSlice sh_rest;         ///< Optional StructuredBuffer<float4> slice for SH degrees 1..3.
        uint        splat_count = 0; ///< Number of Gaussians in `splats`.
        uint        sh_degree   = 0; ///< Spherical harmonics degree (0..3).

        /**
         * @brief Check whether this geometry bundle references a non-empty GPU splat buffer.
         */
        constexpr bool valid() const noexcept { return splat_count > 0 && splats.size > 0; }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_GAUSSIAN_SPLAT_H
