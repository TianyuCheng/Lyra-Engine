#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RendererTypes.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    /**
     * @brief Settings for Temporal Anti-Aliasing (TAA).
     */
    struct TAASettings
    {
        float blend_factor   = 0.08f; // current frame blend weight for stationary pixels
        float variance_gamma = 1.25f; // YCoCg neighborhood variance AABB scale
        bool  enabled        = true;
    };

    /**
     * @brief FrameGraph outputs of the TAA pass.
     */
    struct TAAData
    {
        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_input;
        FrameGraphHandle<FrameGraphTexture> motion_input;
        FrameGraphHandle<FrameGraphTexture> history_input;
        FrameGraphHandle<FrameGraphTexture> color_output;
    };

    /**
     * @brief Temporal Anti-Aliasing (TAA) compute pass with ping-pong HDR history buffers.
     */
    struct TAAPass
    {
    public:
        TAAPass()  = default;
        ~TAAPass() = default;

        TAAPass(const TAAPass&)            = delete;
        TAAPass& operator=(const TAAPass&) = delete;

        TAAPass(TAAPass&&) noexcept            = default;
        TAAPass& operator=(TAAPass&&) noexcept = default;

        bool init(GPUDevice device, Compiler compiler, const SystemResources& system_resources, ShaderCache* shader_cache = nullptr, FileLoader* file_loader = nullptr);
        void destroy();
        void reset_history();

        bool valid() const { return pipeline.valid(); }

        auto add(
            FrameGraphBuilder&                  builder,
            FrameGraphHandle<FrameGraphTexture> input_color,
            FrameGraphHandle<FrameGraphTexture> depth_buffer,
            FrameGraphHandle<FrameGraphTexture> motion_vectors,
            GPUExtent2D                         extent,
            const TAASettings&                  settings = {}) -> TAAData;

    private:
        void ensure_history(GPUExtent2D extent);

        struct alignas(16) TAAPushConstants
        {
            Vector2 inv_screen_size;
            uint    screen_width   = 0;
            uint    screen_height  = 0;
            float   blend_factor   = 0.08f;
            float   variance_gamma = 1.25f;
            uint    history_valid  = 0;
            float   padding        = 0.0f;
        };

        static_assert(sizeof(TAAPushConstants) == 32, "TAAPushConstants must be 32 bytes");

        GPUDevice             device;
        ComputePipelineBundle pipeline;
        GPUSamplerHandle      linear_sampler;

        GPUTexture     history_textures[2];
        GPUTextureView history_views[2];
        GPUExtent2D    history_extent{0, 0};
        uint           history_index = 0;
        bool           history_valid = false;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_TAA_PASS_H
