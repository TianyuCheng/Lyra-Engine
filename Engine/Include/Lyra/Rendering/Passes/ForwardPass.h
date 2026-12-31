#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_FORWARD_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_FORWARD_PASS_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Time.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Rendering/MeshPass.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/MaterialTextureTable.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

namespace lyra
{
    struct ShadowMapPass;
    struct ResourceRetire;

    /**
     * @brief outputs of the forward rasterization pass.
     */
    struct ForwardPassData
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> shadow_map;
        FrameGraphHandle<FrameGraphTexture> spot_shadow_maps;
        FrameGraphHandle<FrameGraphTexture> point_shadow_cubes;
        FrameGraphHandle<FrameGraphBuffer>  cluster_grid_buffer;
        FrameGraphHandle<FrameGraphBuffer>  light_index_list;
        uint                                draw_calls         = 0;
        uint                                triangles_rendered = 0;
    };

    /**
     * @brief input parameters for recording the forward pass into the frame graph.
     */
    struct ForwardPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> shadow_map;
        FrameGraphHandle<FrameGraphTexture> spot_shadow_maps;
        FrameGraphHandle<FrameGraphTexture> point_shadow_cubes;
        const ShadowMapPass*                shadow_pass = nullptr;
        FrameGraphHandle<FrameGraphBuffer>  cluster_grid_buffer;
        FrameGraphHandle<FrameGraphBuffer>  light_index_list;
        GPUBufferSlice                      lights_slice{};
        GPUBufferSlice                      frame_slice{};
        GPUTextureViewHandle                environment_map = {};
        GPUTextureViewHandle                brdf_lut        = {};
        FroxelGridDesc                      froxel{};
        uint                                cluster_grid_x = 0;
        uint                                cluster_grid_y = 0;
        uint                                cluster_grid_z = 0;
        uint                                num_lights     = 0;
        Matrix4x4                           light_view_proj{1.0f};
        const RenderView&                   view;
        const RenderScene&                  scene;
        GPUExtent2D                         extent               = {0, 0};
        GPUTextureFormat                    color_format         = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat                    depth_format         = GPUTextureFormat::DEPTH32FLOAT;
        bool                                depth_prepass_active = false;
        GPULoadOp                           color_load_op        = GPULoadOp::CLEAR;
        GPULoadOp                           depth_load_op        = GPULoadOp::LOAD;
        GPUBuffer                           indirect_buffer      = {};
        View<uint>                          visible_mesh_indices = {};
        bool                                has_visibility       = false;
        FrameTimeContext                    time                 = {};
    };

    /**
     * @brief initialization descriptor for ForwardPass.
     */
    struct ForwardPassDesc
    {
        GPUTextureFormat            color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat            depth_format = GPUTextureFormat::DEPTH32FLOAT;
        Path                        shaders_root = "sys://Shaders";
        Ref<GeometryBindGroupCache> cache        = nullptr;
    };

    /**
     * @brief Forward decoupled scene rasterization pass.
     * Evaluates specialized shading models through MeshPass and MaterialPipelineManager.
     */
    struct ForwardPass
    {
    public:
        ForwardPass()  = default;
        ~ForwardPass() = default;

        ForwardPass(const ForwardPass&)            = delete;
        ForwardPass& operator=(const ForwardPass&) = delete;

        ForwardPass(ForwardPass&&)            = delete;
        ForwardPass& operator=(ForwardPass&&) = delete;

        /**
         * @brief initializes forward rasterization pipeline layouts and uniform buffers.
         */
        bool init(const RenderInitContext& ctx, const ForwardPassDesc& desc = {});

        /**
         * @brief safely destroys GPU pipeline, layouts, and buffers.
         */
        void destroy();

        /**
         * @brief invalidate cached shading-model variant pipelines and retire their GPU handles safely.
         * @param model_id optional specific ShadingModelID to invalidate, or std::nullopt for all variants.
         * @param retire optional ResourceRetire queue for deferred GPU-safe destruction.
         */
        void invalidate_pipelines(Optional<ShadingModelID> model_id = std::nullopt, ResourceRetire* retire = nullptr);

        /**
         * @brief number of compiled shading-model variant pipelines currently cached.
         */
        usize cached_pipeline_count() const { return variant_pipelines.size(); }

        /**
         * @brief records forward rasterization into the frame graph.
         */
        auto add(
            FrameGraphBuilder&       builder,
            const ForwardPassParams& params) -> ForwardPassData;

        bool valid() const { return pipeline_layout.valid(); }

        GPUBindGroupLayoutHandle get_vertex_layout() const
        {
            return pipeline_layout.bind_group_layouts.size() > 1 ? pipeline_layout.bind_group_layouts[1].handle : GPUBindGroupLayoutHandle{};
        }

        Ref<GeometryBindGroupCache> get_geometry_cache() const
        {
            return mesh_pass.get_geometry_cache();
        }

    private:
        /**
         * @brief Uniform buffer for view and projection camera matrices.
         * @note Memory layout directly mirrors struct `Camera` in `sys://Shaders/Forward/Forward.slang`.
         *       Any layout modification must be kept strictly in sync across both C++ and Slang definitions.
         */
        struct alignas(16) ForwardPassUniforms
        {
            Matrix4x4          proj;
            Matrix4x4          view;
            Matrix4x4          inv_proj;
            Matrix4x4          inv_view;
            Vector4            pos_and_intensity;
            Vector4            sun_dir_and_pad;
            Vector4            sun_color_and_pad;
            Matrix4x4          light_view_proj = Matrix4x4(1.0f);
            FroxelGridUniforms froxel;
            Vector4            env_sh[9];
        };

        static_assert(sizeof(ForwardPassUniforms) == 560, "ForwardPassUniforms must be 560 bytes");
        static_assert(alignof(ForwardPassUniforms) == 16, "ForwardPassUniforms must be 16-byte aligned");

        auto make_uniforms(
            const RenderView&     view,
            const RenderScene&    scene,
            const Matrix4x4&      light_vp,
            const GPUExtent2D&    extent,
            const FroxelGridDesc& froxel,
            uint                  cluster_grid_x,
            uint                  cluster_grid_y,
            uint                  cluster_grid_z,
            uint                  num_lights) const -> ForwardPassUniforms;

    private:
        auto get_or_create_pipeline(ShadingModelID shading_model_id) -> GPURenderPipeline;

        GPUDevice                                     device;
        Compiler                                      compiler;
        ShaderCache*                                  shader_cache    = nullptr;
        FileLoader*                                   file_loader     = nullptr;
        ShadingModelID                                canonical_model = 0;
        ShaderAsset                                   canonical_shader;
        ReflectedPipelineLayout                       pipeline_layout;
        MeshPass                                      mesh_pass;
        HashMap<ShadingModelID, RenderPipelineBundle> variant_pipelines;
        GPUBuffer                                     default_cluster_grid_buffer;
        GPUBuffer                                     default_light_index_buffer;
        GPUSamplerHandle                              shadow_sampler;
        GPUTexture                                    default_shadow_map;
        GPUTextureView                                default_shadow_view;
        GPUTexture                                    default_spot_shadow_map;
        GPUTextureView                                default_spot_shadow_view;
        GPUTexture                                    default_point_shadow_map;
        GPUTextureView                                default_point_shadow_view;
        GPUBuffer                                     default_spot_shadows_buffer;
        GPUBuffer                                     default_material_params_buffer;
        GPUSamplerHandle                              environment_sampler;
        GPUTextureViewHandle                          default_env_view;
        GPUTextureViewHandle                          default_brdf_lut_view;
        const MaterialTextureTable*                   material_textures = nullptr;
        MaterialTextureTable                          fallback_material_textures;

        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA8UNORM;
        GPUTextureFormat cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_FORWARD_PASS_H
