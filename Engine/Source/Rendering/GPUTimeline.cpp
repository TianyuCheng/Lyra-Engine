#include <algorithm>
#include <Lyra/Rendering/GPUTimeline.h>

using namespace lyra;

ulong GPUTimeline::signal(GPUDevice device, GPUCommandBuffer cmd, GPUQueueType queue)
{
    const usize idx   = queue_index(queue);
    const ulong value = ++submitted_values[idx];

    if (device.valid() && cmd.handle.valid()) {
        GPUFence fence = device.create_fence();
        if (fence.valid()) {
            cmd.signal(fence, GPUBarrierSync::ALL);
            checkpoints.push_back(GPUTimelineCheckpoint{fence, queue, value});
            return value;
        }
        // Fail closed when fence creation fails on an active device/command buffer:
        // do not advance completed_values so dependent resources are not retired prematurely.
        return value;
    }

    // Fallback when no GPU device/command buffer is active (e.g. headless CPU tests)
    completed_values[idx] = std::max(completed_values[idx], value);
    return value;
}

void GPUTimeline::poll()
{
    if (checkpoints.empty()) return;

    bool blocked[GPU_QUEUE_COUNT] = {false, false, false};

    std::erase_if(checkpoints, [&](GPUTimelineCheckpoint& cp) {
        const usize idx = queue_index(cp.queue);
        if (blocked[idx]) return false;

        if (!cp.fence.valid() || cp.fence.poll()) {
            completed_values[idx] = std::max(completed_values[idx], cp.value);
            if (cp.fence.valid()) {
                cp.fence.destroy();
            }
            return true;
        }

        blocked[idx] = true;
        return false;
    });
}

void GPUTimeline::wait_until(GPUDevice device, GPUQueueType queue, ulong value)
{
    assert(value <= submitted(queue));
    if (is_completed(queue, value)) return;

    for (const auto& cp : checkpoints) {
        if (cp.queue == queue && cp.value == value && cp.fence.valid()) {
            cp.fence.wait();
            completed_values[queue_index(queue)] = value;
            return;
        }
    }

    // A submission without a fence (creation failed) still owns its allocations.
    device.wait();
    completed_values[queue_index(queue)] = value;
}

void GPUTimeline::wait_all()
{
    for (auto& cp : checkpoints) {
        const usize idx = queue_index(cp.queue);
        if (cp.fence.valid()) {
            cp.fence.wait();
            cp.fence.destroy();
        }
        completed_values[idx] = std::max(completed_values[idx], cp.value);
    }
    checkpoints.clear();
}
