#pragma once

#ifndef LYRA_ENGINE_RENDERING_RENDER_EVENT_H
#define LYRA_ENGINE_RENDERING_RENDER_EVENT_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Rendering/FrameGraph.h>

namespace lyra
{
    struct RenderFrameContext;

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

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_RENDER_EVENT_H
