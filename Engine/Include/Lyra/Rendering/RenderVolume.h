#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_VOLUME_H
#define LYRA_ENGINE_RENDERING_RENDER_VOLUME_H

#include <algorithm>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Bounds.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/FrameArena.h>
#include <Lyra/Components/VolumeMedium.h>

namespace lyra
{
    /**
     * @brief Extracted participating medium primitive ready for renderer consumption.
     */
    struct VolumePrimitive
    {
        VolumeShape shape          = VolumeShape::GLOBAL;
        Matrix4x4   local_to_world = Matrix4x4(1.0f);
        Matrix4x4   world_to_local = Matrix4x4(1.0f);
        Bounds3D    world_bounds   = {};
        Vector3     extents        = Vector3(5.0f);
        Vector3     albedo         = Vector3(0.85f, 0.88f, 0.92f);
        float       density        = 0.02f;
        float       anisotropy     = 0.3f;
        Vector3     emission       = Vector3(0.0f);
        float       height_falloff = 0.1f;
        float       base_height    = 0.0f;
        float       edge_falloff   = 0.25f;
        uint        instance_id    = 0;
    };

    /**
     * @brief GPU-packed participating medium matching `GPUVolumeMedium` in `Common/Volumetric.slang`.
     * Total size: 128 bytes, 16-byte aligned.
     */
    struct alignas(16) GPUVolumeMedium
    {
        Matrix4x4 world_to_local      = Matrix4x4(1.0f);                     // 64 bytes
        Vector4   albedo_density      = Vector4(0.85f, 0.88f, 0.92f, 0.02f); // 16 bytes (xyz = albedo, w = density)
        Vector4   emission_anisotropy = Vector4(0.0f, 0.0f, 0.0f, 0.3f);     // 16 bytes (xyz = emission, w = g)
        Vector3   extents             = Vector3(5.0f);                       // 12 bytes
        uint      shape               = 0;                                   // 4 bytes (VolumeShape)
        Vector4   falloff_params      = Vector4(0.1f, 0.0f, 0.25f, 0.02f);   // 16 bytes (x = height_falloff, y = base_height, z = edge_falloff, w = majorant)
    };

    static_assert(sizeof(GPUVolumeMedium) == 128, "GPUVolumeMedium must be 128 bytes");
    static_assert(alignof(GPUVolumeMedium) == 16, "GPUVolumeMedium must be 16-byte aligned");

    /**
     * @brief Stages extracted VolumePrimitives into a FrameArena structured buffer slice.
     */
    struct SceneVolumes
    {
        GPUBufferSlice volumes_slice{};
        uint           volume_count = 0;

        void init(const Vector<VolumePrimitive>& primitives, FrameArena& arena, GPUDevice device = {})
        {
            volume_count = static_cast<uint>(primitives.size());

            Vector<GPUVolumeMedium> gpu_volumes;
            gpu_volumes.reserve(std::max<usize>(1, volume_count));

            for (const auto& vol : primitives) {
                GPUVolumeMedium g{};
                g.world_to_local      = vol.world_to_local;
                g.albedo_density      = Vector4(vol.albedo, std::max(0.0f, vol.density));
                g.emission_anisotropy = Vector4(vol.emission, std::clamp(vol.anisotropy, -0.99f, 0.99f));
                g.extents             = vol.extents;
                g.shape               = static_cast<uint>(vol.shape);
                g.falloff_params      = Vector4(
                    std::max(0.0f, vol.height_falloff),
                    vol.base_height,
                    std::clamp(vol.edge_falloff, 0.0f, 1.0f),
                    std::max(0.0f, vol.density));
                gpu_volumes.push_back(g);
            }

            if (gpu_volumes.empty()) {
                gpu_volumes.push_back(GPUVolumeMedium{});
            }

            volumes_slice = arena.create_uniform(gpu_volumes.data(), gpu_volumes.size() * sizeof(GPUVolumeMedium), 256, device);
        }

        void reset()
        {
            volumes_slice = {};
            volume_count  = 0;
        }

        bool valid() const { return volumes_slice.valid(); }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_VOLUME_H
