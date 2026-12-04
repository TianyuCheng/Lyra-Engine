#pragma once

#ifndef LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RESOURCES_H
#define LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RESOURCES_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Graphics/RHIAPI.h>
#include "GPUDrivenSettings.h"

using namespace lyra;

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

    // Temporal Hi-Z depth history
    GPUTexture     hiz_history_texture;
    GPUTextureView hiz_history_view;
    GPUSampler     point_sampler;

    // Default fallback Hi-Z texture (frame 0)
    GPUTexture     default_hiz_texture;
    GPUTextureView default_hiz_view;

    uint current_instance_capacity  = 0;
    uint current_meshlet_capacity   = 0;
    uint current_mesh_task_capacity = 0;

    /**
     * @brief Allocate initial samplers, fallback Hi-Z texture, and capacity-sized buffers.
     */
    bool init(GPUDevice device, const GPUDrivenSettings& settings);

    /**
     * @brief Destroy all persistent GPU buffers, textures, views, and samplers.
     */
    void destroy();

    /**
     * @brief Release temporal Hi-Z history texture/view on viewport resize.
     */
    void reset_hiz_history();

    /**
     * @brief Grow dynamic GPU buffers if required capacities exceed current allocations.
     */
    void ensure_capacities(
        GPUDevice                device,
        const GPUDrivenSettings& settings,
        uint                     required_instances,
        uint                     required_meshlets,
        uint                     required_mesh_tasks);

private:
    GPUBuffer make_storage_buffer(GPUDevice device, usize size, CString label) const;
    void      create_default_hiz_texture(GPUDevice device);
    void      create_point_sampler(GPUDevice device);
};

#endif // LYRA_MODULES_RENDERING_GPUDRIVEN_GPUDRIVEN_RESOURCES_H
