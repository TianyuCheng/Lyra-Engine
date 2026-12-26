#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_SCENE_H
#define LYRA_ENGINE_RENDERING_RENDER_SCENE_H

#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/RenderLight.h>
#include <Lyra/Rendering/RenderVolume.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderPrimitive.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief flat, cache-friendly scene packet extracted per-frame for renderer consumption.
     */
    struct RenderScene
    {
        // frame timing snapshot
        FrameTimeContext time{};

        // instanced primitive collections
        Vector<MeshPrimitive>          meshes;
        Vector<MeshletPrimitive>       meshlets;
        Vector<SDFPrimitive>           sdfs;
        Vector<BVHPrimitive>           bvh_instances;
        Vector<VolumePrimitive>        volumes;
        Vector<GaussianSplatPrimitive> gaussian_splats;

        // hardware acceleration structure (built when ray tracing is active)
        GPUTlasHandle scene_tlas;
        ulong         ray_tracing_revision = 0;

        bool has_ray_tracing_scene() const
        {
            return scene_tlas.valid() && scene_vbuffer.valid() && scene_ibuffer.valid() &&
                   scene_materials.valid() && emissive_triangles.valid();
        }

        // consolidated geometry views for ray tracing / path tracing
        BufferSlice      scene_vbuffer{};
        BufferSlice      scene_ibuffer{};
        BufferSlice      scene_materials{};
        BufferSlice      emissive_triangles{};
        uint             emissive_triangle_count = 0;
        GPUResourceTable material_textures_table{};

        // lighting and environment
        Vector<RenderLight>  directional_lights;
        Vector<RenderLight>  local_lights;
        GPUTextureViewHandle environment_map;
        Array<Vector4, 9>    env_sh{};
        Vector3              ambient_color     = Vector3(0.03f);
        float                ambient_intensity = 1.0f;
        Vector4              clear_color       = Vector4(0.18f, 0.18f, 0.20f, 1.0f); // neutral engine gray (similar to Unreal/Blender)

        /**
         * @brief clear all extracted primitive and light buffers.
         */
        void clear()
        {
            meshes.clear();
            meshlets.clear();
            sdfs.clear();
            bvh_instances.clear();
            volumes.clear();
            gaussian_splats.clear();
            directional_lights.clear();
            local_lights.clear();
            scene_tlas              = {};
            scene_vbuffer           = {};
            scene_ibuffer           = {};
            scene_materials         = {};
            emissive_triangles      = {};
            emissive_triangle_count = 0;
            material_textures_table = {};
            environment_map         = {};
            env_sh.fill(Vector4(0.0f));
            clear_color = Vector4(0.18f, 0.18f, 0.20f, 1.0f);
            time        = {};
        }

        bool empty() const
        {
            return meshes.empty() && meshlets.empty() && sdfs.empty() && bvh_instances.empty() && gaussian_splats.empty();
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_SCENE_H
