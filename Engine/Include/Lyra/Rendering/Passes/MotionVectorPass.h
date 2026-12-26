#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_MOTION_VECTOR_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_MOTION_VECTOR_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderScene.h>

namespace lyra
{
    /**
     * @brief Screen-space motion vectors published in frame_data for temporal upscaling / frame gen.
     */
    struct MotionVectorTarget
    {
        FrameGraph::TextureHandle motion_vectors;
    };

} // namespace lyra

namespace lyra
{
    /**
     * @brief FrameGraph outputs of the MotionVectorPass.
     */
    struct MotionVectorData
    {
        FrameGraphHandle<FrameGraphTexture> depth_input;
        FrameGraphHandle<FrameGraphTexture> motion_vectors;
    };

    /**
     * @brief initialization descriptor for MotionVectorPass.
     */
    struct MotionVectorPassDesc
    {
        GPUTextureFormat depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

    /**
     * @brief Generates a screen-space RG16FLOAT velocity buffer (curr_uv - prev_uv)
     *        using camera reprojection and per-object previous transforms.
     */
    struct MotionVectorPass
    {
    public:
        MotionVectorPass()  = default;
        ~MotionVectorPass() = default;

        MotionVectorPass(const MotionVectorPass&)            = delete;
        MotionVectorPass& operator=(const MotionVectorPass&) = delete;

        MotionVectorPass(MotionVectorPass&&) noexcept            = default;
        MotionVectorPass& operator=(MotionVectorPass&&) noexcept = default;

        bool init(const RenderInitContext& ctx, const MotionVectorPassDesc& desc = {});

        void destroy();

        bool valid() const { return camera_pipeline.valid(); }

        auto add(
            FrameGraphBuilder&                  builder,
            const RenderView&                   view,
            const RenderScene&                  scene,
            FrameGraphHandle<FrameGraphTexture> depth_buffer,
            GPUExtent2D                         extent,
            View<uint>                          visible_mesh_indices = {},
            bool                                has_visibility       = false) -> MotionVectorData;

    private:
        auto add_camera_motion_pass(
            FrameGraphBuilder&                  builder,
            const RenderView&                   view,
            FrameGraphHandle<FrameGraphTexture> depth_buffer,
            GPUExtent2D                         extent) -> MotionVectorData;

        auto add_object_motion_pass(
            FrameGraphBuilder&                  builder,
            const RenderView&                   view,
            const RenderScene&                  scene,
            FrameGraphHandle<FrameGraphTexture> depth_buffer,
            FrameGraphHandle<FrameGraphTexture> motion_vectors,
            GPUExtent2D                         extent,
            View<uint>                          visible_mesh_indices = {},
            bool                                has_visibility       = false) -> MotionVectorData;

        struct alignas(16) CameraMotionUniforms
        {
            Matrix4x4 unjittered_inv_view_proj;
            Matrix4x4 prev_view_proj;
            uint      width  = 0;
            uint      height = 0;
            uint      pad0   = 0;
            uint      pad1   = 0;
        };

        struct alignas(16) ObjectMotionUniforms
        {
            Matrix4x4 model;
            Matrix4x4 prev_model;
            Matrix4x4 view_proj;
            Matrix4x4 unjittered_view_proj;
            Matrix4x4 prev_view_proj;
        };

        GPUDevice             device;
        ComputePipelineBundle camera_pipeline;
        RenderPipelineBundle  object_pipeline;
        GPUTextureFormat      cached_depth_format = GPUTextureFormat::DEPTH32FLOAT;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_MOTION_VECTOR_PASS_H
