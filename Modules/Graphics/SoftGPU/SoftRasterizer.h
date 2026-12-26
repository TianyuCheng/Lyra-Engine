#pragma once

#ifndef LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTRASTERIZER_H
#define LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTRASTERIZER_H

#include "SoftCommon.h"
#include "SoftTexture.h"
#include <Lyra/Compiler/HostShaderFormat.h>

namespace lyra::softgpu
{
    struct SoftThreadPool;

    struct SoftShadedVertex
    {
        Vector4 position{0.0f}; // clip space (X, Y, Z, W)
        float   varyings[HOST_SHADER_MAX_VARYING_FLOATS]{};
        float   inv_w = 1.0f;
        Vector3 screen{0.0f}; // screen space (x, y, z)
    };

    struct SoftRasterTriangle
    {
        SoftShadedVertex v0;
        SoftShadedVertex v1;
        SoftShadedVertex v2;
    };

    struct SoftViewport
    {
        float x         = 0.0f;
        float y         = 0.0f;
        float width     = 0.0f;
        float height    = 0.0f;
        float min_depth = 0.0f;
        float max_depth = 1.0f;
    };

    struct SoftScissor
    {
        int x      = 0;
        int y      = 0;
        int width  = 0;
        int height = 0;
    };

    struct SoftRasterizerContext
    {
        SoftViewport                viewport;
        SoftScissor                 scissor;
        GPUPrimitiveState           primitive;
        GPUDepthStencilState        depth_stencil;
        GPUColorTargetState         color_target;
        Vector<GPUColorTargetState> color_targets;
        GPUColor                    blend_constant{0, 0, 0, 1};
        GPUStencilValue             stencil_reference = 0;

        SoftTexture*         color_attachment = nullptr;
        uint                 color_layer      = 0;
        Vector<SoftTexture*> color_attachments;
        Vector<uint>         color_layers;
        SoftTexture*         depth_stencil_attachment = nullptr;
        uint                 depth_layer              = 0;

        // fragment shader callable
        void*  fshader_func  = nullptr;
        ushort depth_offset  = 0xFFFF;
        void*  uniform_state = nullptr;
        bool   has_samplers  = false;
    };

    struct SoftRasterizer
    {
    public:
        static void clip_and_project_triangle(const SoftShadedVertex& v0, const SoftShadedVertex& v1, const SoftShadedVertex& v2,
            const SoftViewport& vp, Vector<SoftRasterTriangle>& out_triangles);

        static void rasterize_triangle(const SoftRasterTriangle& tri, const SoftRasterizerContext& ctx);

        static void rasterize_triangle_clamped_y(const SoftRasterTriangle& tri, const SoftRasterizerContext& ctx, int32_t clamp_min_y, int32_t clamp_max_y);

        static void rasterize_triangles(std::span<const SoftRasterTriangle> triangles, const SoftRasterizerContext& ctx, SoftThreadPool* pool = nullptr);
    };
} // namespace lyra::softgpu

#endif // LYRA_MODULES_GRAPHICS_SOFTGPU_SOFTRASTERIZER_H
