#pragma once

#ifndef LYRA_ENGINE_RENDERING_FRAME_SCHEDULER_H
#define LYRA_ENGINE_RENDERING_FRAME_SCHEDULER_H

#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/ResourceRetire.h>

namespace lyra
{
    /// Owns transient GPU storage for one device, independently of renderer plugins and surfaces.
    struct FrameScheduler
    {
        FrameScheduler() = default;
        ~FrameScheduler();

        FrameScheduler(const FrameScheduler&)            = delete;
        FrameScheduler& operator=(const FrameScheduler&) = delete;

        void init(GPUDevice device, uint frames_in_flight);
        void shutdown();

        /// Call once after RHI::new_frame(), before any transient uploads.
        void begin_frame();

        /// Record a graph. Submit the caller's command buffer before end_frame().
        void execute(
            FrameGraphBuilder&               builder,
            GPUCommandBuffer                 command,
            ViewUniforms*                    view_uniforms    = nullptr,
            SceneLighting*                   scene_lighting   = nullptr,
            Vector<FrameGraphExternalWait>   external_waits   = {},
            Vector<FrameGraphExternalSignal> external_signals = {},
            FrameUniforms*                   frame_uniforms   = nullptr);

        /// Track and submit work outside a graph that borrows this frame's storage.
        void submit(GPUCommandBuffer command, GPUQueueType queue = GPUQueueType::DEFAULT);

        /// Seal all queue targets, even if the host skipped acquisition or presentation.
        void end_frame();

        auto get_arena() -> FrameArena& { return arena; }
        auto get_allocator() -> FrameGraphAllocator& { return allocator; }
        auto get_resource_retire() -> ResourceRetire& { return retire; }
        auto get_resource_retire() const -> const ResourceRetire& { return retire; }

    private:
        using QueueTargets = Array<ulong, GPU_QUEUE_COUNT>;

        GPUDevice            device{};
        ResourceRetire       retire;
        FrameGraphAllocator  allocator{&retire};
        FrameArena           arena;
        Vector<QueueTargets> slot_targets;
        bool                 recording = false;
    };
} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_FRAME_SCHEDULER_H
