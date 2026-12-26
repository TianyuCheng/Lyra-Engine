#include <Lyra/Rendering/FrameScheduler.h>

using namespace lyra;

FrameScheduler::~FrameScheduler()
{
    shutdown();
}

void FrameScheduler::init(GPUDevice dev, uint frames_in_flight)
{
    shutdown();
    device           = dev;
    const uint slots = std::max(1u, frames_in_flight);
    retire.init(slots);
    allocator.set_device(device);
    arena.init(device, slots);
    slot_targets.resize(slots);
}

void FrameScheduler::shutdown()
{
    if (slot_targets.empty()) return;
    device.wait();
    allocator.clear();
    allocator.set_device({});
    retire.drain();
    arena.destroy();
    slot_targets.clear();
    device    = {};
    recording = false;
}

void FrameScheduler::begin_frame()
{
    assert(!recording && !slot_targets.empty());
    // The surface wait may not cover compute work or a frame with no presentation.
    const auto& targets  = slot_targets[(arena.current_slot() + 1) % slot_targets.size()];
    auto&       timeline = allocator.get_timeline();
    for (usize i = 0; i < GPU_QUEUE_COUNT; ++i) {
        timeline.wait_until(device, static_cast<GPUQueueType>(i), targets[i]);
    }
    retire.tick();
    allocator.tick();
    arena.tick();
    recording = true;
}

void FrameScheduler::execute(FrameGraphBuilder& builder, GPUCommandBuffer command,
    ViewUniforms* view_uniforms, SceneLighting* scene_lighting,
    Vector<FrameGraphExternalWait>   external_waits,
    Vector<FrameGraphExternalSignal> external_signals,
    FrameUniforms*                   frame_uniforms)
{
    assert(recording);
    if (auto graph = builder.build()) {
        FrameGraphContext ctx{};
        ctx.device           = device;
        ctx.cmdlist          = command;
        ctx.arena            = &arena;
        ctx.view_uniforms    = view_uniforms;
        ctx.scene_lighting   = scene_lighting;
        ctx.frame_uniforms   = frame_uniforms;
        ctx.external_waits   = std::move(external_waits);
        ctx.external_signals = std::move(external_signals);
        graph->execute(&ctx, &allocator);
    }
}

void FrameScheduler::submit(GPUCommandBuffer command, GPUQueueType queue)
{
    assert(recording);
    allocator.get_timeline().signal(device, command, queue);
    command.submit();
}

void FrameScheduler::end_frame()
{
    assert(recording);
    auto&       targets  = slot_targets[arena.current_slot()];
    const auto& timeline = allocator.get_timeline();
    for (usize i = 0; i < GPU_QUEUE_COUNT; ++i) {
        targets[i] = timeline.submitted(static_cast<GPUQueueType>(i));
    }
    recording = false;
}
