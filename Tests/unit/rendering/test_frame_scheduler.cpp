#include <doctest/doctest.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Runtime/RenderLayer.h>
#include <Lyra/Rendering/FrameScheduler.h>

using namespace lyra;

// Fence behavior is overridden only within the scope of a single MockGPU test.
struct ScopedFenceOverrides
{
    RenderAPI*                        api    = RHI::api();
    decltype(RenderAPI::poll_fence)   poll   = api->poll_fence;
    decltype(RenderAPI::wait_fence)   wait   = api->wait_fence;
    decltype(RenderAPI::create_fence) create = api->create_fence;
    decltype(RenderAPI::wait_idle)    idle   = api->wait_idle;

    ~ScopedFenceOverrides()
    {
        api->poll_fence   = poll;
        api->wait_fence   = wait;
        api->create_fence = create;
        api->wait_idle    = idle;
    }
};

TEST_CASE("rendering::shared_gpu_frame_lifecycle")
{
    AppContext     context;
    RenderLayer    layer;
    auto           device    = RHI::get_current_device();
    auto&          scheduler = layer.get_frame_scheduler();
    auto&          retire    = layer.get_resource_retire();
    auto&          allocator = scheduler.get_allocator();
    auto&          timeline  = allocator.get_timeline();
    auto&          arena     = scheduler.get_arena();
    constexpr uint slots     = 2;
    scheduler.init(device, slots);
    REQUIRE_EQ(arena.heap_count(), slots);

    // A transient left over after a resize must age out even on skipped frames.
    GPUTextureDescriptor desc{};
    desc.size    = {32, 32, 1};
    desc.format  = GPUTextureFormat::RGBA8UNORM;
    desc.usage   = GPUTextureUsage::RENDER_ATTACHMENT;
    auto texture = allocator.allocate(desc);
    allocator.recycle(desc, texture);
    CHECK_EQ(allocator.allocated_texture_count(), 1u);

    for (uint frame = 0; frame < 10000; ++frame) {
        const uint prior = arena.current_slot();
        layer.pre_render(context);
        REQUIRE_EQ(arena.current_slot(), (prior + 1) % slots);
        REQUIRE_EQ(timeline.pending_checkpoints(), 0u);

        // Model a pre-render upload followed by zero, one or two view graphs.
        auto upload = arena.create_uniform(frame);
        REQUIRE(upload.valid());
        REQUIRE_EQ(upload.offset, 0u);
        auto pre = device.create_command_buffer({});
        scheduler.submit(pre);

        const uint views = frame % 3;
        for (uint view = 0; view < views; ++view) {
            FrameGraphBuilder builder;
            bool              recorded = false;
            builder.add_pass("View", [](FrameGraphPassBuilder& pass) {
                pass.preserve();
            },
                [&](FrameGraphResources&, FrameGraphContext* ctx) {
                    recorded = true;
                    CHECK_EQ(ctx->arena, &arena);
                    auto slice = ctx->allocate_uniform(64);
                    CHECK_EQ(slice.offset, 256u * (view + 1));
                });
            auto command = device.create_command_buffer({});
            scheduler.execute(builder, command);
            command.submit();
            REQUIRE(recorded);
        }
        REQUIRE_EQ(timeline.pending_checkpoints(), 1u + views);
        REQUIRE_EQ(*upload.as<uint>(), frame);
        REQUIRE_LE(arena.uniform_page_count(), slots);
        layer.post_render(context);
    }
    CHECK_EQ(allocator.allocated_texture_count(), 0u);
    CHECK(retire.empty());
    scheduler.shutdown();
    CHECK_EQ(timeline.pending_checkpoints(), 0u);
    CHECK_EQ(arena.uniform_page_count(), 0u);
    CHECK_EQ(arena.heap_count(), 0u);
}

TEST_CASE("rendering::frame_slot_waits_for_unpresented_work")
{
    FrameScheduler scheduler;
    auto           device = RHI::get_current_device();
    scheduler.init(device, 2);
    auto& timeline = scheduler.get_allocator().get_timeline();

    // Delay completion until the scheduler reuses the compute submission's slot.
    ScopedFenceOverrides overrides;
    static uint          waits;
    waits                     = 0;
    overrides.api->poll_fence = [](GPUFenceHandle) {
        return waits != 0;
    };
    overrides.api->wait_fence = [](GPUFenceHandle) {
        ++waits;
    };

    scheduler.begin_frame();
    auto cmd = device.create_command_buffer({.queue = GPUQueueType::COMPUTE});
    scheduler.submit(cmd, GPUQueueType::COMPUTE);
    scheduler.end_frame();
    scheduler.begin_frame();
    CHECK_EQ(waits, 0u);
    CHECK_EQ(timeline.pending_checkpoints(), 1u);
    scheduler.end_frame();
    scheduler.begin_frame();
    CHECK_EQ(waits, 1u);
    CHECK_EQ(timeline.pending_checkpoints(), 0u);
    scheduler.end_frame();
    scheduler.shutdown();
}

TEST_CASE("rendering::frame_slot_fence_creation_failure")
{
    FrameScheduler scheduler;
    auto           device = RHI::get_current_device();
    scheduler.init(device, 1);
    ScopedFenceOverrides overrides;
    static uint          idle_waits;
    idle_waits                  = 0;
    overrides.api->create_fence = [](GPUFenceHandle&) {
        return false;
    };
    overrides.api->wait_idle = []() {
        ++idle_waits;
    };

    scheduler.begin_frame();
    scheduler.submit(device.create_command_buffer({}));
    scheduler.end_frame();
    CHECK_EQ(idle_waits, 0u);
    scheduler.begin_frame();
    CHECK_EQ(idle_waits, 1u);
    scheduler.end_frame();
    scheduler.begin_frame();
    CHECK_EQ(idle_waits, 1u);
    scheduler.end_frame();
}
