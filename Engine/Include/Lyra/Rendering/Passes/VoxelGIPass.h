#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_VOXEL_GI_PASS_H
#define LYRA_ENGINE_RENDERING_PASSES_VOXEL_GI_PASS_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/Pipeline.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Rendering/SystemResources.h>

namespace lyra
{
    /**
     * @brief Parameters for a single frame of cascaded Voxel GI (clipmap + cone tracing).
     */
    struct VoxelGIPassParams
    {
        FrameGraphHandle<FrameGraphTexture> color_target;
        FrameGraphHandle<FrameGraphTexture> depth_target;
        FrameGraphHandle<FrameGraphTexture> normal_target;
        RenderView                          view{};
        RenderScene                         scene{};
        float                               time = 0.0f;

        // Clipmap geometry & cascade configuration
        uint  clipmap_resolution = 64;
        uint  cascade_count      = 4;
        float base_voxel_size    = 0.25f;

        // Cone tracing & lighting response
        float      diffuse_intensity    = 1.0f;
        float      specular_intensity   = 1.0f;
        float      max_trace_distance   = 64.0f;
        float      normal_offset        = 1.5f;
        uint       diffuse_cones        = 6;
        bool       enable_specular      = true;
        bool       enable_multi_bounce  = false;
        View<uint> visible_mesh_indices = {};
        bool       has_visibility       = false;
    };

    /**
     * @brief FrameGraph outputs from VoxelGIPass.
     */
    struct VoxelGIPassData
    {
        static constexpr uint MAX_CASCADES = 6;
        static constexpr uint ANISO_DIRS   = 6;

        FrameGraphHandle<FrameGraphTexture> color_input;
        FrameGraphHandle<FrameGraphTexture> depth_tex;
        FrameGraphHandle<FrameGraphTexture> normal_tex;
        FrameGraphHandle<FrameGraphTexture> gi_accum_tex;
        FrameGraphHandle<FrameGraphTexture> color_output;
        FrameGraphHandle<FrameGraphBuffer>  accum_buf;

        Array<FrameGraphHandle<FrameGraphTexture>, MAX_CASCADES>                    radiance_cascades{};
        Array<Array<FrameGraphHandle<FrameGraphTexture>, ANISO_DIRS>, MAX_CASCADES> aniso_cascades{};
    };

    /**
     * @brief Cascaded 3D Voxel GI pass (clipmap injection, anisotropic mipmapping, cone tracing).
     */
    struct VoxelGIPass
    {
    public:
        static constexpr uint MAX_CASCADES = 6;
        static constexpr uint ANISO_DIRS   = 6;

        VoxelGIPass()  = default;
        ~VoxelGIPass() = default;

        VoxelGIPass(const VoxelGIPass&)            = delete;
        VoxelGIPass& operator=(const VoxelGIPass&) = delete;

        VoxelGIPass(VoxelGIPass&&) noexcept            = default;
        VoxelGIPass& operator=(VoxelGIPass&&) noexcept = default;

        bool init(
            GPUDevice              device,
            Compiler               compiler,
            const SystemResources& system_resources,
            GPUTextureFormat       color_format,
            ShaderCache*           shader_cache = nullptr,
            FileLoader*            file_loader  = nullptr);
        void destroy();
        void reset_history();

        bool valid() const
        {
            return clear_pipeline.valid() &&
                   inject_screen_pipeline.valid() &&
                   resolve_pipeline.valid() &&
                   aniso_mip_pipeline.valid() &&
                   cone_trace_pipeline.valid() &&
                   composite_pipeline.valid() &&
                   linear_sampler.valid();
        }

        auto add(FrameGraphBuilder& builder, const VoxelGIPassParams& params) -> VoxelGIPassData;

    private:
        void ensure_clipmap(uint resolution, uint cascade_count);
        void destroy_clipmap();

        GPUDevice        device;
        GPUTextureFormat cached_color_format = GPUTextureFormat::RGBA16FLOAT;

        ComputePipelineBundle clear_pipeline;
        ComputePipelineBundle inject_screen_pipeline;
        ComputePipelineBundle resolve_pipeline;
        ComputePipelineBundle aniso_mip_pipeline;
        ComputePipelineBundle cone_trace_pipeline;
        ComputePipelineBundle composite_pipeline;
        GPUSamplerHandle      linear_sampler;

        // Persistent clipmap storage
        uint                                                           cached_resolution   = 0;
        uint                                                           cached_cascades     = 0;
        uint                                                           cached_aniso_mips   = 0;
        uint                                                           frame_index         = 0;
        bool                                                           clipmap_initialized = false;
        GPUBuffer                                                      accum_buffer;
        Array<GPUTexture, MAX_CASCADES>                                radiance_textures{};
        Array<GPUTextureView, MAX_CASCADES>                            radiance_views{};
        Array<Array<GPUTexture, ANISO_DIRS>, MAX_CASCADES>             aniso_textures{};
        Array<Array<GPUTextureView, ANISO_DIRS>, MAX_CASCADES>         aniso_full_views{};
        Array<Array<Vector<GPUTextureView>, ANISO_DIRS>, MAX_CASCADES> aniso_mip_views{};
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_VOXEL_GI_PASS_H
