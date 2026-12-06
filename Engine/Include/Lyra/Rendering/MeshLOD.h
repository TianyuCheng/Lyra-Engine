#pragma once

#ifndef LYRA_ENGINE_RENDERING_MESH_LOD_H
#define LYRA_ENGINE_RENDERING_MESH_LOD_H

#include <cmath>
#include <algorithm>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Bounds.h>
#include <Lyra/Rendering/Geometry.h>
#include <Lyra/Rendering/RenderView.h>

namespace lyra
{
    /**
     * @brief Reusable screen-size mesh LOD selection utilities.
     */
    struct MeshLODSelector
    {
        /**
         * @brief Compute the projected bounding-sphere screen-height fraction for a world-space AABB.
         * @param world_bounds World-space bounding box of the mesh instance.
         * @param view Active camera view parameters.
         * @return Approximate fraction of vertical viewport height covered by the bounding sphere.
         */
        static float compute_screen_diameter(const Bounds3D& world_bounds, const RenderView& view)
        {
            const float proj_scale = std::abs(view.projection[1][1]);
            if (proj_scale <= 1e-5f) {
                return 1.0f;
            }

            const float radius = glm::length(world_bounds.extents());
            if (radius <= 1e-6f) {
                return 1.0f;
            }

            const float dist = glm::length(world_bounds.center() - view.camera_position);
            return (radius * proj_scale) / std::max(dist, radius + 1e-4f);
        }

        /**
         * @brief Select the appropriate LOD index for a cached mesh entry.
         * @param entry Cached GPU geometry entry containing LODs and screen_size thresholds.
         * @param world_bounds World-space bounding box of the mesh instance.
         * @param view Active camera view parameters.
         * @return Selected LOD index in [0, entry.lods.size() - 1].
         */
        static uint select(const MeshGeometryEntry& entry, const Bounds3D& world_bounds, const RenderView& view)
        {
            if (entry.lods.size() <= 1) {
                return 0;
            }

            const float screen_diameter = compute_screen_diameter(world_bounds, view);

            uint selected = 0;
            for (uint i = 1; i < static_cast<uint>(entry.lods.size()); ++i) {
                if (screen_diameter < entry.lods[i].screen_size) {
                    selected = i;
                }
            }
            return selected;
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_MESH_LOD_H
