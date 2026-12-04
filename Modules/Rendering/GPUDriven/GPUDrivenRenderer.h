#pragma once

#ifndef LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RENDERER_H
#define LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RENDERER_H

#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/Passes/HiZPyramidPass.h>
#include <Lyra/Rendering/Passes/SkyPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include "GPUDrivenSettings.h"
#include "GPUDrivenTypes.h"
#include "GPUDrivenResources.h"

using namespace lyra;

/**
 * @brief GPU-Driven two-phase culling and indirect rendering pipeline.
 */
struct GPUDrivenRenderer
{
    GPUDrivenRenderer()  = default;
    ~GPUDrivenRenderer() = default;

    /**
     * @brief Initialize compute/render pipelines, passes, and persistent GPU resources.
     */
    bool init(
        GPUDevice        in_device,
        Compiler         in_compiler,
        GPUTextureFormat color_fmt = GPUTextureFormat::RGBA8UNORM,
        GPUTextureFormat depth_fmt = GPUTextureFormat::DEPTH32FLOAT);

    /**
     * @brief Release all owned GPU resources and pipelines.
     */
    void shutdown();

    /**
     * @brief Handle viewport resize and invalidate temporal Hi-Z history.
     */
    void resize(uint width, uint height);

    /**
     * @brief Execute the GPU-driven frame graph for the current frame context.
     */
    FrameGraph::TextureHandle render(const RenderFrameContext& ctx);

    /**
     * @brief Apply TOML configuration settings.
     */
    bool configure(const TOML& config);

    /**
     * @brief Serialize current settings to TOML.
     */
    TOML serialize() const;

    /**
     * @brief Render ImGui inspector controls and culling telemetry.
     */
    void draw_inspector();

    /**
     * @brief Retrieve latest frame rendering statistics.
     */
    void get_statistics(RendererStats& out_stats) const { out_stats = stats; }

    /**
     * @brief Store initial renderer descriptor (for deferred RHI initialization).
     */
    void set_descriptor(const RendererDescriptor& desc);

private:
    bool ensure_initialized(const RenderFrameContext& ctx);
    void init_pipelines();

    GPUCameraData build_camera_data(const RenderFrameContext& ctx, GPUExtent2D extent) const;
    void          collect_scene_instances(
                 const RenderScene&                     scene,
                 Vector<GPUDrivenInstanceData>&         out_instances,
                 Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p1,
                 Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p2) const;

    FrameGraphHandle<FrameGraphTexture> allocate_hdr_target(
        FrameGraphBuilder& builder,
        GPUExtent2D        extent) const;

    FrameGraphHandle<FrameGraphTexture> add_background_pass(
        FrameGraphBuilder&                  builder,
        const RenderFrameContext&           ctx,
        GPUExtent2D                         extent,
        FrameGraphHandle<FrameGraphTexture> hdr_color);

    void add_cull_pass(
        FrameGraphBuilder&                   builder,
        CullingPhase                         phase,
        const GPUCameraData&                 cam_data,
        const Vector<GPUDrivenInstanceData>& instances,
        FrameGraphHandle<FrameGraphTexture>  hiz_input);

    void add_draw_pass(
        FrameGraphBuilder&                  builder,
        CullingPhase                        phase,
        FrameGraphHandle<FrameGraphTexture> hdr_color,
        FrameGraphHandle<FrameGraphTexture> depth_target,
        uint                                num_draws);

    RendererDescriptor descriptor{};
    GPUDrivenSettings  settings{};
    RendererStats      stats{};
    GPUDrivenTelemetry telemetry{};

    // RHI resources and compiler
    GPUDevice device{};
    Compiler  compiler{};

    // GPU-driven culling & render pipelines
    ComputePipelineBundle cull_instance_pipeline;
    ComputePipelineBundle cull_meshlet_pipeline;
    RenderPipelineBundle  render_pipeline;

    // Persistent GPU buffers and temporal Hi-Z resources
    GPUDrivenResources resources;

    // Composed engine passes
    passes::HiZPyramidPass  hiz_pass;
    passes::SkyPass         skybox_pass;
    passes::TonemappingPass tonemap_pass;

    GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
    GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    bool             initialized         = false;
};

#endif // LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RENDERER_H
