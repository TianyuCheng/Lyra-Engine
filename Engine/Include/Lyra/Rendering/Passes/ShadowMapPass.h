#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_SHADOW_MAP_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_SHADOW_MAP_PASS_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHIDescs.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/SceneLighting.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/GeometryBindGroupCache.h>

namespace lyra
{
    /**
     * @brief Settings for cascaded and local shadow mapping.
     */
    struct ShadowMapSettings
    {
        bool  enabled          = true;
        uint  resolution       = 2048;
        uint  local_resolution = 1024;
        uint  cascade_count    = 1;
        float bias             = 0.005f;
        float csm_split_lambda = 0.85f;
        uint  pcf_samples      = 16;
        float pcf_radius       = 0.002f;
    };

    /**
     * @brief outputs of the shadow mapping pass (directional cascades, spotlights, and point lights).
     */
    struct ShadowMapData
    {
        FrameGraphHandle<FrameGraphTexture> shadow_map_array;
        FrameGraphHandle<FrameGraphTexture> spot_shadow_maps;
        FrameGraphHandle<FrameGraphTexture> point_shadow_cubes;
        FrameGraphHandle<FrameGraphTexture> point_shadow_depth;
        GPUBufferSlice                      spot_shadows_slice{};
        uint                                spot_shadow_count  = 0;
        uint                                point_shadow_count = 0;
    };

    /**
     * @brief initialization descriptor for ShadowMapPass.
     */
    struct ShadowMapPassDesc
    {
        GPUTextureFormat            depth_format = GPUTextureFormat::DEPTH32FLOAT;
        Path                        shaders_root = "sys://Shaders";
        Ref<GeometryBindGroupCache> cache        = nullptr;
    };

    /**
     * @brief Cascaded shadow mapping pass renders scene geometry from the directional light's perspective
     * into layered shadow map cascades.
     */
    struct ShadowMapPass
    {
    public:
        explicit ShadowMapPass() = default;
        virtual ~ShadowMapPass() = default;

        ShadowMapPass(const ShadowMapPass&)            = delete;
        ShadowMapPass& operator=(const ShadowMapPass&) = delete;

        ShadowMapPass(ShadowMapPass&&) noexcept            = default;
        ShadowMapPass& operator=(ShadowMapPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx, const ShadowMapPassDesc& desc = {});

        void destroy();

        bool valid() const
        {
            return pipeline.valid() && point_pipeline.valid() && geometry_cache && geometry_cache->valid();
        }

        GPUBindGroupLayoutHandle get_vertex_layout() const
        {
            return pipeline.layout.bind_group_layouts.size() > 1
                       ? pipeline.layout.bind_group_layouts[1].handle
                       : GPUBindGroupLayoutHandle{};
        }

        void set_geometry_cache(Ref<GeometryBindGroupCache> cache) { geometry_cache = cache; }
        auto get_geometry_cache() const -> Ref<GeometryBindGroupCache> { return geometry_cache; }

        auto get_light_view_proj() const -> const Matrix4x4& { return light_vp; }
        auto get_spot_array_view() const -> GPUTextureViewHandle { return cached_spot_array_view.handle; }
        auto get_point_cube_view() const -> GPUTextureViewHandle { return cached_point_cube_view.handle; }
        auto get_spot_shadows_slice() const -> GPUBufferSlice { return cached_spot_shadows_slice; }

        auto add(
            FrameGraphBuilder& builder,
            const RenderView&  view,
            const RenderScene& scene,
            uint               cascade_count       = 1,
            uint               resolution          = 2048,
            uint               local_resolution    = 1024,
            View<uint>         shadow_mesh_indices = {},
            bool               has_visibility      = false) -> ShadowMapData;

    private:
        struct ShadowCascadeData
        {
            Matrix4x4 light_view_proj;
            Vector4   light_pos_and_range{0.0f};
        };

        /**
         * @brief Per-instance immediate push constants for shadow depth vertex pulling.
         * @note Memory layout directly mirrors the GPU shader layout of struct `InstanceData` in
         *       `sys://Shaders/Forward/ShadowDepth.slang`. Any layout modification must be kept strictly
         *       in sync across both C++ and Slang shader definitions.
         */
        struct alignas(16) InstanceData
        {
            Matrix4x4 model;
            uint      position_offset = 0;
            uint      padding0        = 0;
            uint      padding1        = 0;
            uint      padding2        = 0;
        };
        static_assert(sizeof(InstanceData) == 80);
        static_assert(offsetof(InstanceData, position_offset) == 64);

        GPUDevice                   device;
        RenderPipelineBundle        pipeline;
        RenderPipelineBundle        point_pipeline;
        Ref<GeometryBindGroupCache> geometry_cache;
        GPUTextureFormat            cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
        Matrix4x4                   light_vp{1.0f};

        GPUTextureHandle       cached_spot_texture{};
        GPUTextureView         cached_spot_array_view{};
        Vector<GPUTextureView> cached_spot_layer_views;

        GPUTextureHandle       cached_point_texture{};
        GPUTextureView         cached_point_cube_view{};
        Vector<GPUTextureView> cached_point_face_views;

        GPUBufferSlice cached_spot_shadows_slice{};
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_SHADOW_MAP_PASS_H
