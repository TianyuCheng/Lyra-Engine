#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_EVENT_H
#define LYRA_ENGINE_RENDERING_RENDER_EVENT_H

#include <Lyra/Rendering/Froxel.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Rendering/FrameGraph.h>

// macro collision with Windows GDI
#undef OPAQUE
#undef TRANSPARENT

namespace lyra
{
    struct RenderFrameContext;
    struct ShadowMapPass;

    /**
     * @brief FrameGraph hook points invoked by renderers during frame recording.
     */
    enum struct RenderEvent : uint
    {
        FRAME_PRE,     ///< Per-frame setup, culling, and GPU buffer uploads.
        SHADOW,        ///< Shadow map generation.
        DEPTH_PREPASS, ///< Early-Z / Hi-Z pyramid construction.
        BACKGROUND,    ///< Clear, sky, and atmosphere background.
        OPAQUE,        ///< Main opaque geometry / GBuffer / visibility / path trace.
        OPAQUE_POST,   ///< GI, SSAO, SSR, decals, volumetrics, and clouds (depth + opaque ready).
        TRANSPARENT,   ///< Alpha-blended geometry, water, and particles.
        UPSCALE,       ///< Motion vectors & temporal/spatial upscaling (render_extent -> display_extent).
        POST_PROCESS,  ///< Auto-exposure, bloom, depth of field, and vignette (display_extent).
        TONEMAP,       ///< HDR -> LDR tone mapping.
        OVERLAY,       ///< Editor grid, gizmos, and debug overlays.
        FRAME_POST,    ///< Frame interpolation, telemetry readback, and history swap.
    };

    /**
     * @brief Callback signature for RenderEvent hooks.
     */
    using RenderEventCallback = Delegate<void(const RenderFrameContext&)>;

    /**
     * @brief Active scene color and depth targets published in frame_data for cross-feature chaining.
     */
    struct SceneTargets
    {
        FrameGraph::TextureHandle color;
        FrameGraph::TextureHandle depth;
    };

    /**
     * @brief Shadow map targets published in frame_data for opaque/translucent shading features.
     */
    struct ShadowTargets
    {
        FrameGraph::TextureHandle shadow_map_array;
        FrameGraph::TextureHandle spot_shadow_maps;
        FrameGraph::TextureHandle point_shadow_cubes;
        Matrix4x4                 light_view_proj = Matrix4x4(1.0f);
        GPUBufferSlice            spot_shadows_slice{};
        GPUTextureViewHandle      spot_array_view{};
        GPUTextureViewHandle      point_cube_view{};
        const ShadowMapPass*      shadow_pass = nullptr;
    };

    /**
     * @brief Clustered light culling buffers published in frame_data for Forward+ and Deferred features.
     */
    struct LightCullingTargets
    {
        FrameGraph::BufferHandle cluster_grid_buffer;
        FrameGraph::BufferHandle light_index_list;
        FrameGraph::BufferHandle stats_buffer;
        GPUBufferSlice           lights_slice{};
        FroxelGridDesc           froxel{};
        uint                     cluster_grid_x = 0;
        uint                     cluster_grid_y = 0;
        uint                     cluster_grid_z = 24;
        uint                     num_lights     = 0;
    };

    /**
     * @brief Tracks whether SceneTargets color/depth still need clearing before OPAQUE.
     */
    struct BackgroundState
    {
        bool needs_color_clear = true;
        bool needs_depth_clear = true;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_EVENT_H
