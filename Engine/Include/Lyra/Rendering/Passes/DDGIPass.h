#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_DDGI_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_DDGI_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    /**
     * @brief Parameters for a single frame of Dynamic Diffuse Global Illumination (DDGI).
     */
    struct DDGIPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> normal_target;
        RenderView                          view{};
        RenderScene                         scene{};

        // Probe volume configuration
        Vector3  volume_origin      = Vector3(-6.0f, -1.0f, -6.0f);
        bool     follow_camera      = false;
        Vector3i probe_counts       = Vector3i(10, 6, 10);
        float    probe_spacing      = 1.5f;
        uint     rays_per_probe     = 128;
        float    hysteresis         = 0.96f;
        float    indirect_intensity = 1.0f;
        float    max_ray_distance   = 24.0f;
        float    normal_bias        = 0.25f;
        float    chebyshev_bias     = 0.01f;
        float    irradiance_gamma   = 2.0f;
        bool     enable_relocation  = true;
        bool     enable_classify    = true;
    };

    /**
     * @brief FrameGraph outputs from DDGIPass.
     */
    struct DDGIPassData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_tex;
        FrameGraphHandle<FrameGraphTexture> normal_tex;
        FrameGraphHandle<FrameGraphTexture> irr_atlas;
        FrameGraphHandle<FrameGraphTexture> dist_atlas;
        FrameGraphHandle<FrameGraphTexture> gi_tex;
        FrameGraphHandle<FrameGraphTexture> color_output;
        FrameGraphHandle<FrameGraphBuffer>  probe_state_buf;
        FrameGraphHandle<FrameGraphBuffer>  ray_buf;
    };

    /**
     * @brief Hardware RayQuery DDGI volume pass (raytrace, relocate/classify, irradiance/distance update, evaluate).
     */
    struct DDGIPass
    {
    public:
        static constexpr uint IRR_TEXELS_PER_PROBE  = 8u;
        static constexpr uint DIST_TEXELS_PER_PROBE = 16u;

        DDGIPass()  = default;
        ~DDGIPass() = default;

        DDGIPass(const DDGIPass&)            = delete;
        DDGIPass& operator=(const DDGIPass&) = delete;

        DDGIPass(DDGIPass&&) noexcept            = default;
        DDGIPass& operator=(DDGIPass&&) noexcept = default;

        bool init(
            GPUDevice              device,
            Compiler               compiler,
            const SystemResources& system_resources,
            GPUTextureFormat       color_format,
            ShaderCache*           shader_cache = nullptr,
            FileLoader*            file_loader  = nullptr);
        void destroy();
        void reset_history();

        bool valid() const
        {
            return raytrace_pipeline.valid() &&
                   relocate_classify_pipeline.valid() &&
                   update_irradiance_pipeline.valid() &&
                   update_distance_pipeline.valid() &&
                   evaluate_pipeline.valid() &&
                   composite_pipeline.valid() &&
                   linear_sampler.valid();
        }

        auto add(FrameGraphBuilder& builder, const DDGIPassParams& params) -> DDGIPassData;

    private:
        void ensure_storage(Vector3i probe_counts, uint rays_per_probe);
        void destroy_storage();

        GPUDevice        device;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;

        ComputePipelineBundle raytrace_pipeline;
        ComputePipelineBundle relocate_classify_pipeline;
        ComputePipelineBundle update_irradiance_pipeline;
        ComputePipelineBundle update_distance_pipeline;
        ComputePipelineBundle evaluate_pipeline;
        ComputePipelineBundle composite_pipeline;
        GPUSamplerHandle      linear_sampler;

        Vector3i cached_probe_counts = Vector3i(0);
        uint     cached_rays         = 0;
        Vector3i prev_scroll_offset  = Vector3i(0);
        uint     frame_index         = 0;
        bool     history_initialized = false;

        GPUTexture     irradiance_atlas;
        GPUTextureView irradiance_view;
        GPUTexture     distance_atlas;
        GPUTextureView distance_view;
        GPUBuffer      probe_state_buffer;
        GPUBuffer      ray_buffer;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_DDGI_PASS_H
