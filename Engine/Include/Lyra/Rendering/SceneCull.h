#pragma once

#ifndef LYRA_ENGINE_RENDERING_SCENE_CULL_H
#define LYRA_ENGINE_RENDERING_SCENE_CULL_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Bounds.h>
#include <Lyra/Utilities/Memory.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/BitFlags.h>
#include <Lyra/Utilities/Geometry.h>
#include <Lyra/Utilities/Intersect.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct RenderWorld;

    /**
     * @brief Bitmask of primitive collections included in a SceneCull query.
     */
    enum struct CullPrimitiveType : uint
    {
        NONE           = 0x0,
        MESH           = 1u << 0,
        MESHLET        = 1u << 1,
        SDF            = 1u << 2,
        VOLUME         = 1u << 3,
        GAUSSIAN_SPLAT = 1u << 4,
        ALL            = MESH | MESHLET | SDF | VOLUME | GAUSSIAN_SPLAT,
    };
} // namespace lyra

ENABLE_BIT_FLAGS(lyra::CullPrimitiveType);

namespace lyra
{
    using CullPrimitiveFlags = BitFlags<CullPrimitiveType>;

    /**
     * @brief Attribute filters applied during a SceneCull query.
     */
    struct CullFilter
    {
        CullPrimitiveFlags primitive_types   = CullPrimitiveType::ALL;
        bool               cast_shadows_only = false;
    };

    /**
     * @brief Per-primitive-type index spans returned by a SceneCull query.
     *
     * Indices refer to elements in the corresponding RenderScene vectors.
     * Spans are backed by the frame's MemoryArena (zero heap allocations).
     */
    struct CullResult
    {
        View<uint> mesh_indices;
        View<uint> meshlet_indices;
        View<uint> sdf_indices;
        View<uint> volume_indices;
        View<uint> gaussian_splat_indices;

        bool empty() const
        {
            return mesh_indices.empty() &&
                   meshlet_indices.empty() &&
                   sdf_indices.empty() &&
                   volume_indices.empty() &&
                   gaussian_splat_indices.empty();
        }
    };

    /**
     * @brief Description of a composable culling query.
     */
    struct CullQueryDesc
    {
        Optional<Bounds3D>   bounds;
        Optional<Sphere>     sphere;
        Optional<Frustum>    frustum;
        Optional<CullResult> source;
        CullFilter           filter = {};

        /**
         * @brief Test a world-space AABB against all active spatial predicates (cheapest-first).
         */
        inline bool test_bounds(const Bounds3D& item_bounds) const
        {
            if (bounds && !bounds->overlaps(item_bounds)) {
                return false;
            }
            if (sphere && !lyra::overlaps(*sphere, item_bounds)) {
                return false;
            }
            if (frustum && !lyra::intersects(*frustum, item_bounds)) {
                return false;
            }
            return true;
        }
    };

    /**
     * @brief Fluent, chainable culling query builder executed against RenderWorld.
     *
     * Example:
     * @code
     * CullResult vis = ctx.cull()
     *     .bounds(region)
     *     .sphere(cam_pos, max_range)
     *     .frustum(ctx.view)
     *     .execute(ctx.frame_arena);
     * @endcode
     */
    struct CullQuery
    {
        const RenderWorld* world = nullptr;
        CullQueryDesc      desc  = {};

        explicit CullQuery(const RenderWorld* in_world = nullptr) : world(in_world) {}

        CullQuery& bounds(const Bounds3D& b)
        {
            desc.bounds = b;
            return *this;
        }

        CullQuery& sphere(const Sphere& s)
        {
            desc.sphere = s;
            return *this;
        }

        CullQuery& sphere(Vector3 center, float radius)
        {
            return sphere(Sphere(center, radius));
        }

        CullQuery& frustum(const Frustum& f)
        {
            desc.frustum = f;
            return *this;
        }

        CullQuery& frustum(const RenderView& view)
        {
            Frustum f;
            for (uint i = 0; i < 6; ++i) {
                const Vector4& p = view.frustum_planes[i];
                f.planes[i]      = Plane(Vector3(p.x, p.y, p.z), p.w);
            }
            return frustum(f);
        }

        CullQuery& primitives(CullPrimitiveFlags types)
        {
            desc.filter.primitive_types = types;
            return *this;
        }

        CullQuery& shadows_only(bool enabled = true)
        {
            desc.filter.cast_shadows_only = enabled;
            return *this;
        }

        CullQuery& from(const CullResult& prev)
        {
            desc.source = prev;
            return *this;
        }

        CullResult execute(MemoryArena* arena) const;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SCENE_CULL_H
