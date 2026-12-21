#pragma once

#ifndef LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RESOURCES_H
#define LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RESOURCES_H

#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Graphics/RHITypes.h>

#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/SystemResources.h>
#include <Lyra/Rendering/Passes/GPUDrivenSettings.h>

namespace lyra
{

    /**
     * @brief initialization descriptor for GPUDrivenResources.
     */
    struct GPUDrivenResourcesDesc
    {
        GPUDrivenSettings settings = {};
    };

    /**
     * @brief Manages persistent GPU buffers, Hi-Z history textures, and samplers
     *        for the GPU-driven rendering pipeline.
     */
    struct GPUDrivenResources
    {
        // Persistent GPU buffers
        GPUBuffer camera_buffer;
        GPUBuffer instance_buffer;
        GPUBuffer indirect_draw_buffer_phase1;
        GPUBuffer indirect_draw_buffer_phase2;
        GPUBuffer meshlet_desc_buffer;
        GPUBuffer mesh_draw_commands_phase1;
        GPUBuffer mesh_draw_commands_phase2;
        GPUBuffer visibility_history_buffer;
        GPUBuffer visible_meshlets_phase1;
        GPUBuffer visible_meshlets_phase2;
        GPUBuffer readback_draw_p1;
        GPUBuffer readback_draw_p2;
        GPUBuffer material_buffer;
        GPUBuffer dummy_storage_buffer;
        GPUBuffer vis_dispatch_args_buffer;
        GPUBuffer vis_tile_coords_buffer;
        GPUBuffer vis_tile_flags_buffer;
        GPUBuffer vis_tile_offsets_buffer;

        // Temporal Hi-Z depth history
        GPUTexture       hiz_history_texture;
        GPUTextureView   hiz_history_view;
        GPUSamplerHandle point_sampler;

        // Default fallback Hi-Z texture (frame 0)
        GPUTexture     default_hiz_texture;
        GPUTextureView default_hiz_view;

        // Bindless material texture table & fallback white texture
        GPUResourceTable     material_texture_table;
        GPUTextureViewHandle default_white_view;
        GPUSamplerHandle     linear_sampler;

        uint current_instance_capacity  = 0;
        uint current_meshlet_capacity   = 0;
        uint current_mesh_task_capacity = 0;
        uint current_vis_tile_capacity  = 0;
        uint pending_readback_draws     = 0;
        bool pending_readback_two_phase = false;

        /**
         * @brief Allocate initial samplers, fallback Hi-Z texture, and capacity-sized buffers.
         */
        bool init(const RenderInitContext& ctx, const GPUDrivenResourcesDesc& desc = {});

        /**
         * @brief Destroy all persistent GPU buffers, textures, views, and samplers.
         */
        void destroy();

        /**
         * @brief Release temporal Hi-Z history texture/view on viewport resize.
         */
        void reset_hiz_history();

        /**
         * @brief Ensure temporal Hi-Z history texture matches the given depth extent.
         */
        void ensure_hiz_history(GPUDevice device, GPUExtent2D depth_extent);

        /**
         * @brief Return the active Hi-Z view (previous frame's history or frame-0 fallback).
         */
        auto active_hiz_view() const -> GPUTextureViewHandle;

        /**
         * @brief Record a CPU->GPU buffer upload via a retired staging buffer.
         */
        void upload_buffer(GPUDevice device, GPUCommandEncoder& cmd, const GPUBuffer& dst, const void* data, usize size);

        /**
         * @brief Read back previous frame's indirect draw counts to update culling telemetry.
         */
        void read_telemetry(uint& out_phase1_culled, uint& out_phase2_revealed);

        /**
         * @brief Copy current frame's indirect draw buffers into readback buffers.
         */
        void record_telemetry_copy(GPUCommandEncoder& cmd, uint num_draws, bool two_phase_enabled);

        /**
         * @brief Destroy staging buffers from previous frames.
         */
        void flush_retired_staging();

        /**
         * @brief Grow dynamic GPU buffers if required capacities exceed current allocations.
         */
        void ensure_capacities(
            GPUDevice                device,
            const GPUDrivenSettings& settings,
            uint                     required_instances,
            uint                     required_meshlets,
            uint                     required_mesh_tasks);

        /**
         * @brief Grow tile classification coordinate buffer if required tile count exceeds current capacity.
         */
        void ensure_tile_capacity(GPUDevice device, uint required_tile_slots);

    private:
        struct RetiredStagingBuffer
        {
            GPUBuffer buffer;
            uint      frames_remaining = 2;
        };

        Vector<RetiredStagingBuffer> retired_staging;
        GPUExtent2D                  hiz_history_extent{0, 0};

        auto make_storage_buffer(GPUDevice device, usize size, CString label) const -> GPUBuffer;
        void create_default_hiz_texture(GPUDevice device);
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_PASSES_GPUDRIVEN_RESOURCES_H
