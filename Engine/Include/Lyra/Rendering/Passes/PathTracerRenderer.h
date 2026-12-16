#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_RENDERER_H
#define LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_RENDERER_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/SkyPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/Passes/PathTracerSettings.h>

namespace lyra
{
    struct RenderFrameContext;

    struct alignas(16) PathTracerPushConstants
    {
        uint    width                      = 0;
        uint    height                     = 0;
        uint    sample_index               = 0;
        uint    max_bounces                = 4;
        uint    frame_seed                 = 0;
        float   exposure                   = 1.0f;
        uint    debug_mode                 = 0;
        uint    num_emissive_triangles     = 0;
        uint    samples_per_pixel          = 1;
        uint    rr_min_depth               = 3;
        float   rr_threshold               = 0.1f;
        uint    flags                      = 0; // bit 0: vndf, bit 1: mis, bit 2: restir_di, bit 3: has_materials, bit 4: restir_gi, bit 5: radiance_cache, bit 6: has_env_map, bit 7: restir_pt
        float   radiance_cache_cell_size   = 0.25f;
        uint    radiance_cache_capacity    = 0;
        uint    radiance_cache_min_samples = 4;
        uint    background_mode            = 1;
        Vector4 clear_color                = Vector4(0.12f, 0.12f, 0.14f, 1.0f);
        uint    volume_count               = 0;
        uint    _volume_pad[3]             = {0u, 0u, 0u};
    };
    static_assert(sizeof(PathTracerPushConstants) == 96, "PathTracerPushConstants must be 96 bytes");

    struct alignas(16) RadianceCachePushConstants
    {
        uint  capacity    = 0;
        uint  frame_index = 0;
        uint  max_samples = 64;
        uint  max_age     = 120;
        float cell_size   = 0.25f;
        uint  clear_only  = 0;
        uint  reserved0   = 0;
        uint  reserved1   = 0;
    };
    static_assert(sizeof(RadianceCachePushConstants) == 32, "RadianceCachePushConstants must be 32 bytes");

    struct alignas(16) AtrousPushConstants
    {
        uint  width     = 0;
        uint  height    = 0;
        int   step_size = 1;
        float sigma_l   = 4.0f;
        float sigma_n   = 32.0f;
        float sigma_z   = 1.0f;
        uint  iteration = 0;
        uint  reserved  = 0;
    };
    static_assert(sizeof(AtrousPushConstants) == 32, "AtrousPushConstants must be 32 bytes");

    struct alignas(16) ReSTIRDIPushConstants
    {
        uint  width                  = 0;
        uint  height                 = 0;
        uint  frame_seed             = 0;
        uint  num_emissive_triangles = 0;
        uint  initial_candidates     = 8;
        uint  temporal_max_m         = 20;
        uint  spatial_neighbors      = 4;
        float spatial_radius         = 16.0f;
        uint  has_history            = 0;
        uint  reserved0              = 0;
        uint  reserved1              = 0;
        uint  reserved2              = 0;
    };
    static_assert(sizeof(ReSTIRDIPushConstants) == 48, "ReSTIRDIPushConstants must be 48 bytes");

    struct alignas(16) ReSTIRGIPushConstants
    {
        uint  width                  = 0;
        uint  height                 = 0;
        uint  frame_seed             = 0;
        uint  max_bounces            = 4;
        uint  num_emissive_triangles = 0;
        uint  temporal_max_m         = 16;
        uint  spatial_neighbors      = 4;
        float spatial_radius         = 16.0f;
        uint  has_history            = 0;
        uint  has_surfaces           = 0;
        uint  has_materials          = 0;
        uint  reserved               = 0;
    };
    static_assert(sizeof(ReSTIRGIPushConstants) == 48, "ReSTIRGIPushConstants must be 48 bytes");

    struct alignas(16) ReSTIRPTPushConstants
    {
        uint  width                      = 0;
        uint  height                     = 0;
        uint  frame_seed                 = 0;
        uint  max_bounces                = 4;
        uint  num_emissive_triangles     = 0;
        uint  temporal_max_m             = 16;
        uint  spatial_neighbors          = 4;
        float spatial_radius             = 16.0f;
        float roughness_threshold        = 0.25f;
        uint  has_history                = 0;
        uint  has_materials              = 0;
        uint  use_radiance_cache         = 0;
        float radiance_cache_cell_size   = 0.25f;
        uint  radiance_cache_capacity    = 0;
        uint  radiance_cache_min_samples = 4;
        uint  reserved                   = 0;
    };
    static_assert(sizeof(ReSTIRPTPushConstants) == 64, "ReSTIRPTPushConstants must be 64 bytes");

    // gpu-side byte sizes matching Common/ReSTIR.slang & Common/RadianceCache.slang
    constexpr GPUSize64 RESTIR_SURFACE_SAMPLE_SIZE = 48;
    constexpr GPUSize64 RESTIR_DI_RESERVOIR_SIZE   = 32;
    constexpr GPUSize64 RESTIR_GI_RESERVOIR_SIZE   = 64;
    constexpr GPUSize64 RESTIR_PT_RESERVOIR_SIZE   = 80;
    constexpr GPUSize64 RADIANCE_CACHE_CELL_SIZE   = 32;
    constexpr GPUSize64 RADIANCE_CACHE_ACCUM_SIZE  = 32;

    struct PathTracerRenderer
    {
        RendererDescriptor descriptor;
        PathTracerSettings settings;
        RendererStats      stats;
        uint               rays_traced = 0;

        // device, compiler & pipelines
        GPUDevice             device;
        Compiler              compiler;
        GPURayTracingPipeline rt_pipeline;
        ComputePipelineBundle path_trace_pipeline;

        // atrous denoising, sky & tonemapping passes
        ComputePipelineBundle atrous_pipeline;
        SkyPass               skybox_pass;
        TonemappingPass       tonemap_pass;
        RenderFeatureSet      features;
        GPUTextureFormat      cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureViewHandle  fallback_env_view;
        GPUSamplerHandle      env_sampler;

        // restir di pipelines & ping-pong resources
        ComputePipelineBundle restir_initial_pipeline;
        ComputePipelineBundle restir_temporal_pipeline;
        ComputePipelineBundle restir_spatial_pipeline;
        GPUBuffer             restir_surface_buffers[2];
        GPUBuffer             restir_reservoir_buffers[2];
        GPUBuffer             restir_temp_reservoir_buffer;
        GPUTexture            restir_direct_tex;
        GPUTextureView        restir_direct_view;
        GPUExtent2D           restir_extent{0, 0};
        uint                  restir_history_index = 0;
        bool                  restir_history_valid = false;
        bool                  restir_direct_init   = false;

        // restir gi pipelines & ping-pong resources
        ComputePipelineBundle restir_gi_initial_pipeline;
        ComputePipelineBundle restir_gi_temporal_pipeline;
        ComputePipelineBundle restir_gi_spatial_pipeline;
        GPUBuffer             restir_gi_reservoir_buffers[2];
        GPUBuffer             restir_gi_temp_reservoir_buffer;
        GPUTexture            restir_gi_tex;
        GPUTextureView        restir_gi_view;
        bool                  restir_gi_init = false;

        // restir pt pipelines & ping-pong resources
        ComputePipelineBundle restir_pt_initial_pipeline;
        ComputePipelineBundle restir_pt_temporal_pipeline;
        ComputePipelineBundle restir_pt_spatial_pipeline;
        GPUBuffer             restir_pt_reservoir_buffers[2];
        GPUBuffer             restir_pt_temp_reservoir_buffer;
        GPUTexture            restir_pt_tex;
        GPUTextureView        restir_pt_view;
        bool                  restir_pt_init = false;

        // world-space radiance cache pipeline & buffers
        ComputePipelineBundle radiance_cache_pipeline;
        GPUBuffer             radiance_cache_cells;
        GPUBuffer             radiance_cache_accum;
        uint                  radiance_cache_alloc_capacity = 0;
        bool                  radiance_cache_needs_clear    = false;

        // shader binding table & accumulation buffers
        GPUBuffer      sbt_buffer;
        GPUTexture     accumulation_tex;
        GPUTextureView accumulation_view;
        GPUExtent2D    accumulation_extent{0, 0};

        // fallback acceleration structure if scene lacks tlas
        GPUTlas   fallback_tlas;
        GPUBlas   fallback_blas;
        GPUBuffer fallback_scratch;
        GPUBuffer fallback_vbuffer;
        GPUBuffer fallback_ibuffer;
        GPUBuffer fallback_ebuffer;
        GPUBuffer fallback_mbuffer;

        // temporal accumulation state
        uint      accumulated_frames       = 0;
        bool      accumulation_initialized = false;
        Matrix4x4 prev_view_proj{0.0f};

        auto init(const RenderInitContext& ctx) -> bool;
        auto init_path_tracer_pipelines() -> bool;
        auto init_atrous_pipeline() -> bool;
        auto init_restir_pipelines() -> bool;
        auto init_restir_gi_pipelines() -> bool;
        auto init_restir_pt_pipelines() -> bool;
        auto init_radiance_cache_pipeline() -> bool;
        auto setup_sbt(GPUDevice dev) -> void;
        auto setup_fallback_as(GPUDevice dev) -> void;
        auto ensure_accumulation_texture(GPUExtent2D extent) -> void;
        auto ensure_restir_resources(GPUExtent2D extent, bool need_di, bool need_gi, bool need_pt = false) -> void;
        auto ensure_radiance_cache_resources(bool need_cache) -> void;
        auto destroy_restir_resources() -> void;
        auto destroy_radiance_cache_resources() -> void;
        auto cleanup() -> void;

        auto add_restir_di_pass(
            const RenderFrameContext& ctx,
            GPUExtent2D               extent,
            GPUTlasHandle             active_tlas) -> void;

        auto add_restir_gi_pass(
            const RenderFrameContext& ctx,
            GPUExtent2D               extent,
            GPUTlasHandle             active_tlas,
            bool                      has_surfaces) -> void;

        auto add_restir_pt_pass(
            const RenderFrameContext& ctx,
            GPUExtent2D               extent,
            GPUTlasHandle             active_tlas,
            bool                      use_radiance_cache) -> void;

        auto add_path_tracer_pass(
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            GPUTlasHandle                       active_tlas,
            bool                                use_denoiser,
            bool                                use_restir_di,
            bool                                use_restir_gi,
            bool                                use_restir_pt,
            bool                                use_radiance_cache,
            const GPUTextureDescriptor&         raw_desc,
            FrameGraphHandle<FrameGraphTexture> background_tex) -> FrameGraphHandle<FrameGraphTexture>;

        auto add_radiance_cache_pass(
            const RenderFrameContext&           ctx,
            FrameGraphHandle<FrameGraphTexture> after_pass) -> void;

        auto add_atrous_denoise_passes(
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            const GPUTextureDescriptor&         raw_desc,
            FrameGraphHandle<FrameGraphTexture> input) -> FrameGraphHandle<FrameGraphTexture>;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_PATHTRACER_RENDERER_H
