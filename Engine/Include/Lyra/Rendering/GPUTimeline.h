#pragma once

#ifndef LYRA_ENGINE_RENDERING_GPU_TIMELINE_H
#define LYRA_ENGINE_RENDERING_GPU_TIMELINE_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    inline constexpr usize GPU_QUEUE_COUNT = 3;

    constexpr usize queue_index(GPUQueueType queue) noexcept
    {
        const usize idx = static_cast<usize>(queue);
        return idx < GPU_QUEUE_COUNT ? idx : 0;
    }

    /**
     * @brief Fence checkpoint recorded on a specific GPU queue at a monotonic timeline value.
     */
    struct GPUTimelineCheckpoint
    {
        GPUFence     fence;
        GPUQueueType queue = GPUQueueType::DEFAULT;
        ulong        value = 0;
    };

    /**
     * @brief Multi-queue GPU timeline tracker using per-submission GPUFence checkpoints.
     */
    struct GPUTimeline
    {
    public:
        /**
         * @brief Record a GPU signal on the given command buffer and queue, returning the new timeline value.
         */
        ulong signal(GPUDevice device, GPUCommandBuffer cmd, GPUQueueType queue = GPUQueueType::DEFAULT);

        /**
         * @brief Poll pending fence checkpoints and advance completed timeline values.
         */
        void poll();

        /// Wait for a specific submitted value without blocking on newer frames.
        void wait_until(GPUDevice device, GPUQueueType queue, ulong value);

        /**
         * @brief Wait for all pending checkpoints across all queues to complete and destroy their fences.
         */
        void wait_all();

        /**
         * @brief Query the highest completed timeline value for a queue.
         */
        ulong completed(GPUQueueType queue) const { return completed_values[queue_index(queue)]; }

        /**
         * @brief Query the highest submitted timeline value for a queue.
         */
        ulong submitted(GPUQueueType queue) const { return submitted_values[queue_index(queue)]; }

        /**
         * @brief Check whether a specific timeline value on a queue has completed.
         */
        bool is_completed(GPUQueueType queue, ulong value) const
        {
            return value == 0 || completed_values[queue_index(queue)] >= value;
        }

        /**
         * @brief Number of pending uncompleted fence checkpoints.
         */
        usize pending_checkpoints() const { return checkpoints.size(); }

    private:
        ulong submitted_values[GPU_QUEUE_COUNT] = {0, 0, 0};
        ulong completed_values[GPU_QUEUE_COUNT] = {0, 0, 0};

        Vector<GPUTimelineCheckpoint> checkpoints;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_GPU_TIMELINE_H
