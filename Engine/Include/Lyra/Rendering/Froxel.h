#pragma once

#ifndef LYRA_ENGINE_RENDERING_FROXEL_H
#define LYRA_ENGINE_RENDERING_FROXEL_H

#include <cmath>
#include <algorithm>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/RenderView.h>

namespace lyra
{
    /**
     * @brief Depth slicing distribution along the camera view Z axis for a froxel grid.
     */
    enum struct FroxelDepthDistribution : uint
    {
        EXPONENTIAL = 0, ///< Logarithmic/exponential slicing: near * (far / near)^(slice / N).
        LINEAR      = 1, ///< Uniform linear slicing: near + (far - near) * (slice / N).
    };

    /**
     * @brief Configuration for partitioning a camera frustum into a 3D froxel grid.
     */
    struct FroxelGridConfig
    {
        uint                    tile_size_x        = 16;
        uint                    tile_size_y        = 16;
        uint                    depth_slices       = 24;
        FroxelDepthDistribution depth_distribution = FroxelDepthDistribution::EXPONENTIAL;
    };

    /**
     * @brief Resolved 3D froxel grid dimensions and frustum bounds for a specific view.
     */
    struct FroxelGridDesc
    {
        uint                    grid_x             = 0;
        uint                    grid_y             = 0;
        uint                    grid_z             = 24;
        uint                    tile_size_x        = 16;
        uint                    tile_size_y        = 16;
        float                   near_plane         = 0.1f;
        float                   far_plane          = 100.0f;
        Vector2                 screen_resolution  = {0.0f, 0.0f};
        FroxelDepthDistribution depth_distribution = FroxelDepthDistribution::EXPONENTIAL;

        /**
         * @brief Constructs a froxel grid descriptor from a screen extent, depth planes, and config.
         */
        static FroxelGridDesc from_extent(
            GPUExtent2D             extent,
            float                   near_p,
            float                   far_p,
            const FroxelGridConfig& config = {})
        {
            const uint tile_x   = std::max(1u, config.tile_size_x);
            const uint tile_y   = std::max(1u, config.tile_size_y);
            const uint slices_z = std::max(1u, config.depth_slices);

            const float clamped_near = near_p > 0.0f ? near_p : 0.1f;
            const float clamped_far  = far_p > clamped_near ? far_p : std::max(clamped_near + 0.1f, 100.0f);

            FroxelGridDesc desc{};
            desc.grid_x             = std::max(1u, (extent.width + tile_x - 1u) / tile_x);
            desc.grid_y             = std::max(1u, (extent.height + tile_y - 1u) / tile_y);
            desc.grid_z             = slices_z;
            desc.tile_size_x        = tile_x;
            desc.tile_size_y        = tile_y;
            desc.near_plane         = clamped_near;
            desc.far_plane          = clamped_far;
            desc.screen_resolution  = Vector2(static_cast<float>(extent.width), static_cast<float>(extent.height));
            desc.depth_distribution = config.depth_distribution;
            return desc;
        }

        /**
         * @brief Constructs a froxel grid descriptor from a RenderView and config.
         */
        static FroxelGridDesc from_view(
            const RenderView&       view,
            const FroxelGridConfig& config = {})
        {
            return from_extent(view.render_extent, view.near_plane, view.far_plane, config);
        }

        /// Returns total number of froxels (grid_x * grid_y * grid_z).
        uint total_froxels() const
        {
            return grid_x * grid_y * grid_z;
        }

        /// Converts 3D froxel coordinates (x, y, z) to a flat 1D index.
        uint froxel_index(uint x, uint y, uint z) const
        {
            return x + y * grid_x + z * grid_x * grid_y;
        }

        /// Maps a normalized or integer depth slice in [0, grid_z] to view-space depth Z.
        float slice_to_view_z(float slice) const
        {
            const float t      = std::clamp(slice / static_cast<float>(std::max(1u, grid_z)), 0.0f, 1.0f);
            const float safe_n = std::max(near_plane, 0.001f);
            const float safe_f = std::max(far_plane, safe_n + 0.1f);

            if (depth_distribution == FroxelDepthDistribution::LINEAR) {
                return safe_n + (safe_f - safe_n) * t;
            }
            const float log_ratio = std::log(safe_f / safe_n);
            return safe_n * std::exp(log_ratio * t);
        }

        /// Maps a view-space depth Z to a continuous depth slice in [0, grid_z].
        float view_z_to_slice(float view_depth_z) const
        {
            const float safe_n   = std::max(near_plane, 0.001f);
            const float safe_f   = std::max(far_plane, safe_n + 0.1f);
            const float linear_z = std::clamp(view_depth_z, safe_n, safe_f);

            if (depth_distribution == FroxelDepthDistribution::LINEAR) {
                return ((linear_z - safe_n) / (safe_f - safe_n)) * static_cast<float>(grid_z);
            }
            const float log_ratio = std::log(safe_f / safe_n);
            return (std::log(linear_z / safe_n) / log_ratio) * static_cast<float>(grid_z);
        }

        /// Computes the clamped 1D froxel index for a screen pixel position and view-space depth Z.
        uint compute_froxel_index(float screen_x, float screen_y, float view_depth_z) const
        {
            if (grid_x == 0 || grid_y == 0 || grid_z == 0) {
                return 0;
            }
            const float fx = std::clamp(screen_x / static_cast<float>(std::max(1u, tile_size_x)), 0.0f, static_cast<float>(grid_x - 1u));
            const float fy = std::clamp(screen_y / static_cast<float>(std::max(1u, tile_size_y)), 0.0f, static_cast<float>(grid_y - 1u));
            const float sz = view_z_to_slice(view_depth_z);

            const uint cx = static_cast<uint>(fx);
            const uint cy = static_cast<uint>(fy);
            const uint cz = static_cast<uint>(std::clamp(sz, 0.0f, static_cast<float>(grid_z - 1u)));
            return froxel_index(cx, cy, cz);
        }
    };

    /**
     * @brief GPU uniform buffer / push-constant block matching `FroxelGridParams` in `Common.Froxel`.
     * Total size: 48 bytes, 16-byte aligned.
     */
    struct alignas(16) FroxelGridUniforms
    {
        Vector4 screen_and_planes  = {0.0f, 0.0f, 0.1f, 100.0f}; ///< xy = screen_resolution, z = near_plane, w = far_plane
        uint    grid_x             = 0;
        uint    grid_y             = 0;
        uint    grid_z             = 24;
        uint    tile_size_x        = 16;
        uint    tile_size_y        = 16;
        uint    depth_distribution = 0;
        uint    pad0               = 0;
        uint    pad1               = 0;

        /// Packs a `FroxelGridDesc` into GPU-aligned `FroxelGridUniforms`.
        static FroxelGridUniforms from_desc(const FroxelGridDesc& desc)
        {
            FroxelGridUniforms u{};
            u.screen_and_planes  = Vector4(desc.screen_resolution.x, desc.screen_resolution.y, desc.near_plane, desc.far_plane);
            u.grid_x             = desc.grid_x;
            u.grid_y             = desc.grid_y;
            u.grid_z             = desc.grid_z;
            u.tile_size_x        = desc.tile_size_x;
            u.tile_size_y        = desc.tile_size_y;
            u.depth_distribution = static_cast<uint>(desc.depth_distribution);
            return u;
        }
    };

    static_assert(sizeof(FroxelGridUniforms) == 48, "FroxelGridUniforms must be 48 bytes");
    static_assert(alignof(FroxelGridUniforms) == 16, "FroxelGridUniforms must be 16-byte aligned");

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FROXEL_H
