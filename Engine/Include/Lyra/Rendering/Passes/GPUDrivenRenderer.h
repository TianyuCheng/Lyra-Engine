#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RENDERER_H
#define LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RENDERER_H

#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/RenderFeature.h>
#include <Lyra/Rendering/Passes/SkyPass.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/GBufferPass.h>
#include <Lyra/Rendering/Passes/GPUSortPass.h>
#include <Lyra/Rendering/MaterialTextureTable.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/Passes/GPUDrivenTypes.h>
#include <Lyra/Rendering/Passes/HiZPyramidPass.h>
#include <Lyra/Rendering/GeometryBindGroupCache.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>
#include <Lyra/Rendering/Passes/GPUDrivenSettings.h>
#include <Lyra/Rendering/Passes/GPUDrivenResources.h>

namespace lyra
{

    /**
     * @brief Output mode for GPUDrivenRenderer::execute_opaque().
     */
    enum struct GPUDrivenOutputMode : uint
    {
        SHADED_HDR, ///< Visibility buffer -> compute tile shading -> SceneTargets::color
        GBUFFER,    ///< Visibility buffer -> G-Buffer resolve -> publishes GBufferData
    };

    /**
     * @brief initialization descriptor for GPUDrivenRenderer.
     */
    struct GPUDrivenRendererDesc
    {
        GPUTextureFormat color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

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
        bool init(const RenderInitContext& ctx, const GPUDrivenRendererDesc& desc = {});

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
        auto render(const RenderFrameContext& ctx) -> RenderFrameOutputs;

        /**
         * @brief Execute only the core GPU-driven opaque/visibility/shading/motion-vector passes
         *        against SceneTargets + optional ShadowTargets in frame_data.
         */
        void execute_opaque(const RenderFrameContext& ctx);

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

        void                set_output_mode(GPUDrivenOutputMode mode) { output_mode = mode; }
        GPUDrivenOutputMode get_output_mode() const { return output_mode; }

        bool is_initialized() const { return initialized; }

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
        auto init_pipelines() -> Result<void>;
        auto init_meshlet_pipeline() -> Result<void>;
        auto init_visibility_pipelines() -> Result<void>;
        void destroy_resources();
        auto get_or_create_vis_gbuffer_pipeline(ShadingModelID shading_model_id) -> GPURenderPipeline;
        auto get_or_create_meshlet_pipeline(ShadingModelID shading_model_id) -> GPURenderPipeline;
        auto get_or_create_vis_shading_compute_pipeline(ShadingModelID shading_model_id) -> GPUComputePipeline;

        auto build_camera_data(const RenderFrameContext& ctx, GPUExtent2D extent) const -> GPUCameraData;
        void collect_scene_data(
            const RenderScene&                     scene,
            Vector<GPUDrivenInstanceData>&         out_instances,
            Vector<MaterialParams>&                out_materials,
            Vector<uint8_t>&                       out_material_params_bytes,
            Vector<GPUBufferHandle>&               out_geometry_buffers,
            Vector<ShadingModelID>&                out_shading_models,
            HashMap<ShadingModelID, uint>&         out_shading_buckets,
            Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p1,
            Vector<GPUDrawIndexedIndirectCommand>& out_draw_cmds_p2) const;

        FrameGraphHandle<FrameGraphTexture> allocate_hdr_target(
            FrameGraphBuilder& builder,
            GPUExtent2D        extent) const;

        FrameGraphHandle<FrameGraphTexture> allocate_vis_buffer_target(
            FrameGraphBuilder& builder,
            GPUExtent2D        extent) const;

        FrameGraphHandle<FrameGraphTexture> add_background_pass(
            FrameGraphBuilder&                  builder,
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            FrameGraphHandle<FrameGraphTexture> hdr_color);

        void add_cull_pass(
            FrameGraphBuilder&                           builder,
            CullingPhase                                 phase,
            const GPUCameraData&                         cam_data,
            const Vector<GPUDrivenInstanceData>&         instances,
            const Vector<MaterialParams>&                materials,
            const Vector<GPUDrawIndexedIndirectCommand>& draw_cmds_p1,
            const Vector<GPUDrawIndexedIndirectCommand>& draw_cmds_p2,
            FrameGraphHandle<FrameGraphTexture>          hiz_input);

        FrameGraphHandle<FrameGraphTexture> add_vis_draw_pass(
            FrameGraphBuilder&                  builder,
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            CullingPhase                        phase,
            FrameGraphHandle<FrameGraphTexture> vis_buffer,
            FrameGraphHandle<FrameGraphTexture> depth_target,
            const Vector<GPUBufferHandle>&      geometry_buffers,
            uint                                num_draws);

        FrameGraphHandle<FrameGraphTexture> add_vis_shading_compute_pass(
            FrameGraphBuilder&                   builder,
            const RenderFrameContext&            ctx,
            GPUExtent2D                          extent,
            FrameGraphHandle<FrameGraphTexture>  vis_buffer,
            FrameGraphHandle<FrameGraphTexture>  hdr_color,
            FrameGraphHandle<FrameGraphTexture>  shadow_map,
            const Vector<GPUBufferHandle>&       geometry_buffers,
            const Vector<ShadingModelID>&        active_shading_models,
            const HashMap<ShadingModelID, uint>& shading_buckets,
            const Vector<uint8_t>&               material_params_bytes);

        GBufferData add_vis_gbuffer_resolve_pass(
            FrameGraphBuilder&                   builder,
            const RenderFrameContext&            ctx,
            GPUExtent2D                          extent,
            FrameGraphHandle<FrameGraphTexture>  vis_buffer,
            FrameGraphHandle<FrameGraphTexture>  depth_target,
            const Vector<GPUBufferHandle>&       geometry_buffers,
            const Vector<ShadingModelID>&        active_shading_models,
            const HashMap<ShadingModelID, uint>& shading_buckets,
            const Vector<uint8_t>&               material_params_bytes);

        FrameGraphHandle<FrameGraphTexture> add_translucent_forward_pass(
            FrameGraphBuilder&                  builder,
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            FrameGraphHandle<FrameGraphTexture> hdr_color,
            FrameGraphHandle<FrameGraphTexture> depth_target,
            FrameGraphHandle<FrameGraphTexture> shadow_map);

        FrameGraphHandle<FrameGraphTexture> add_motion_vectors_pass(
            FrameGraphBuilder&                  builder,
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            FrameGraphHandle<FrameGraphTexture> vis_buffer,
            FrameGraphHandle<FrameGraphTexture> depth_target,
            const Vector<GPUBufferHandle>&      geometry_buffers);

        void add_meshlet_draw_pass(
            FrameGraphBuilder&                  builder,
            const RenderFrameContext&           ctx,
            GPUExtent2D                         extent,
            FrameGraphHandle<FrameGraphTexture> hdr_color,
            FrameGraphHandle<FrameGraphTexture> depth_target);

        void add_hiz_history_copy_pass(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> hiz_texture,
            GPUExtent2D                         depth_extent);

        void add_telemetry_readback_pass(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> hdr_color,
            uint                                num_draws);

        RendererDescriptor descriptor{};
        GPUDrivenSettings  settings{};
        RendererStats      stats{};
        GPUDrivenTelemetry telemetry{};

        // RHI resources and compiler
        GPUDevice device{};
        Compiler  compiler{};

        // GPU-driven culling & render pipelines
        ComputePipelineBundle                         cull_instance_pipeline;
        ComputePipelineBundle                         cull_meshlet_pipeline;
        RenderPipelineBundle                          render_pipeline;
        RenderPipelineBundle                          meshlet_pipeline;
        GPUShaderModule                               meshlet_task_shader;
        GPUShaderModule                               meshlet_mesh_shader;
        HashMap<ShadingModelID, RenderPipelineBundle> meshlet_variant_pipelines;
        GPUBindGroupLayout                            meshlet_bind_group_layout;
        GPUPipelineLayout                             meshlet_pipeline_layout;
        bool                                          mesh_shader_supported = false;

        // Visibility Buffer & Deferred Material Shading pipelines
        RenderPipelineBundle                           vis_buffer_pipeline;
        RenderPipelineBundle                           vis_buffer_double_sided_pipeline;
        RenderPipelineBundle                           vis_buffer_alpha_pipeline;
        GPUBindGroupLayout                             vis_buffer_bgl;
        GPUPipelineLayout                              vis_buffer_pl;
        ComputePipelineBundle                          mat_classify_pipeline;
        ComputePipelineBundle                          mat_compact_pipeline;
        PrefixSumPass                                  prefix_sum_pass;
        GPUBindGroupLayout                             vis_shading_cs_bgl;
        GPUBindGroupLayout                             vis_shading_params_bgl;
        GPUPipelineLayout                              vis_shading_cs_pl;
        const MaterialTextureTable*                    material_textures = nullptr;
        MaterialTextureTable                           fallback_material_textures;
        HashMap<ShadingModelID, ComputePipelineBundle> vis_shading_cs_pipelines;
        GPUBindGroupLayout                             vis_gbuffer_bgl;
        GPUPipelineLayout                              vis_gbuffer_pl;
        HashMap<ShadingModelID, RenderPipelineBundle>  vis_gbuffer_pipelines;
        RenderPipelineBundle                           vis_translucent_pipeline;
        GPUBindGroupLayout                             vis_translucent_bgl;
        GPUPipelineLayout                              vis_translucent_pl;
        ComputePipelineBundle                          motion_vectors_pipeline;

        // Persistent GPU buffers and temporal Hi-Z resources
        GPUDrivenResources resources;

        // Composed engine passes
        ForwardPass                 forward_pass;
        ShadowMapPass               shadow_pass;
        LightCullingPass            light_culling_pass;
        HiZPyramidPass              hiz_pass;
        SkyPass                     skybox_pass;
        TAAPass                     taa_pass;
        TonemappingPass             tonemap_pass;
        Ref<GeometryBindGroupCache> geometry_bind_group_cache;
        RenderFeatureSet            features;

        GPUDrivenOutputMode output_mode         = GPUDrivenOutputMode::SHADED_HDR;
        GPUTextureFormat    cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat    cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
        bool                initialized         = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RENDERER_H
