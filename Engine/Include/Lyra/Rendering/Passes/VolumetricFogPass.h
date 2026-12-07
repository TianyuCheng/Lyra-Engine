#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_VOLUMETRIC_FOG_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_VOLUMETRIC_FOG_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>

namespace lyra
{
    /**
     * @brief Parameters for a single frame of froxel-based volumetric fog.
     */
    struct VolumetricFogPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        RenderView                          view{};
        RenderScene                         scene{};
        float                               time = 0.0f;

        // Froxel grid configuration
        uint  tile_size        = 8;
        uint  depth_slices     = 64;
        float max_fog_distance = 150.0f;
        float temporal_blend   = 0.85f;

        // Optional global height fog fallback (used when > 0 in addition to VolumeMedium primitives)
        float   global_density = 0.008f;
        float   height_falloff = 0.15f;
        float   base_height    = 0.0f;
        float   anisotropy     = 0.45f;
        Vector3 global_albedo  = Vector3(0.85f, 0.88f, 0.92f);

        // Fallback directional sunlight (overridden by scene directional light when present)
        Vector3 sun_color     = Vector3(1.0f, 0.95f, 0.85f);
        float   sun_intensity = 3.0f;

        // Optional directional cloud shadow map
        FrameGraphHandle<FrameGraphTexture> cloud_shadow_map;
        Matrix4x4                           cloud_light_view_proj = Matrix4x4(1.0f);
    };

    /**
     * @brief FrameGraph outputs from VolumetricFogPass.
     */
    struct VolumetricFogPassData
    {
        FrameGraphHandle<FrameGraphTexture> media_tex;
        FrameGraphHandle<FrameGraphTexture> emission_tex;
        FrameGraphHandle<FrameGraphTexture> light_in_tex;
        FrameGraphHandle<FrameGraphTexture> light_out_tex;
        FrameGraphHandle<FrameGraphTexture> accum_tex;
        FrameGraphHandle<FrameGraphTexture> depth_tex;
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> cloud_shadow_tex;
        FrameGraphHandle<FrameGraphTexture> color_output;
    };

    /**
     * @brief 4-stage froxel-based volumetric fog pass (Inject, Light+Reproject, Integrate, Composite).
     */
    struct VolumetricFogPass
    {
    public:
        VolumetricFogPass()  = default;
        ~VolumetricFogPass() = default;

        VolumetricFogPass(const VolumetricFogPass&)            = delete;
        VolumetricFogPass& operator=(const VolumetricFogPass&) = delete;

        VolumetricFogPass(VolumetricFogPass&&) noexcept            = default;
        VolumetricFogPass& operator=(VolumetricFogPass&&) noexcept = default;

        bool init(
            GPUDevice        device,
            Compiler         compiler,
            GPUTextureFormat color_format,
            ShaderCache*     shader_cache = nullptr);
        void destroy();
        void reset_history();

        bool valid() const
        {
            return initialized &&
                   inject_pipeline.valid() &&
                   light_pipeline.valid() &&
                   integrate_pipeline.valid() &&
                   composite_pipeline.valid();
        }

        auto add(FrameGraphBuilder& builder, const VolumetricFogPassParams& params) -> VolumetricFogPassData;

    private:
        void ensure_history(GPUExtent3D extent);

        GPUDevice             device;
        GPUTextureFormat      cached_color_format = GPUTextureFormat::RGBA16FLOAT;
        ComputePipelineBundle inject_pipeline;
        ComputePipelineBundle light_pipeline;
        ComputePipelineBundle integrate_pipeline;
        ComputePipelineBundle composite_pipeline;
        GPUSampler            linear_sampler;
        GPUTexture            fallback_cloud_tex;
        GPUTextureView        fallback_cloud_view;
        GPUTexture            history_textures[2];
        GPUTextureView        history_views[2];
        GPUExtent3D           history_extent{0, 0, 0};
        uint                  history_index = 0;
        bool                  history_valid = false;
        bool                  initialized   = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_VOLUMETRIC_FOG_PASS_H
