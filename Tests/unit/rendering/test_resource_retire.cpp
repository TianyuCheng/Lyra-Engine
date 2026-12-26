#include <doctest/doctest.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Rendering/GPUTimeline.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/MaterialTextureTable.h>

using namespace lyra;

TEST_CASE("rendering::resource_retire" * doctest::description("ResourceRetire composite multi-type deferred retirement"))
{
    auto device = RHI::get_current_device();

    SUBCASE("Initialization and initial state")
    {
        ResourceRetire retire;
        CHECK(retire.empty());
        CHECK(retire.size() == 0);

        retire.init(3);
        CHECK(retire.empty());
        CHECK(retire.size() == 0);
    }

    SUBCASE("Retiring diverse GPU resource types")
    {
        ResourceRetire retire;
        retire.init(2);

        // create real mock GPU resources
        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "retire_buffer";
        buf_desc.size  = 128;
        buf_desc.usage = GPUBufferUsage::STORAGE;
        auto buffer    = device.create_buffer(buf_desc);

        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "retire_texture";
        tex_desc.size   = GPUExtent3D{64, 64, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        auto texture    = device.create_texture(tex_desc);

        GPUSamplerDescriptor samp_desc{};
        samp_desc.label = "retire_sampler";
        auto sampler    = device.create_sampler(samp_desc);

        auto fence = device.create_fence();

        REQUIRE(buffer.valid());
        REQUIRE(texture.valid());
        REQUIRE(sampler.valid());
        REQUIRE(fence.valid());

        // retire individually
        retire.retire(buffer);
        CHECK(retire.size() == 1);
        CHECK(!retire.empty());

        // retire multiple via variadic template
        retire.retire(texture, sampler, fence);
        CHECK(retire.size() == 4);

        // typed queue sizes
        CHECK(retire.get_queue<GPUBuffer>().size() == 1);
        CHECK(retire.get_queue<GPUTexture>().size() == 1);
        CHECK(retire.get_queue<GPUSampler>().size() == 1);
        CHECK(retire.get_queue<GPUFence>().size() == 1);

        // advance 1 frame (resources remain pending)
        retire.tick();
        CHECK(retire.size() == 4);

        // advance 2nd frame (exceeds frames_in_flight=2 -> flushes)
        retire.tick();
        CHECK(retire.empty());
        CHECK(retire.size() == 0);
    }

    SUBCASE("Drain on shutdown flushes all queues immediately")
    {
        ResourceRetire retire;
        retire.init(3);

        GPUBufferDescriptor desc1{};
        desc1.size  = 64;
        desc1.usage = GPUBufferUsage::STORAGE;
        auto buf1   = device.create_buffer(desc1);

        GPUBufferDescriptor desc2{};
        desc2.size  = 64;
        desc2.usage = GPUBufferUsage::STORAGE;
        auto buf2   = device.create_buffer(desc2);

        retire.retire(buf1);
        retire.tick();
        retire.retire(buf2);

        CHECK(retire.size() == 2);

        retire.drain();
        CHECK(retire.empty());
        CHECK(retire.size() == 0);
    }
}

TEST_CASE("rendering::material_texture_table_lifetime" * doctest::description("MaterialTextureTable non-movability, deferred slot reclamation, and reserve retirement"))
{
    static_assert(!std::is_move_constructible_v<MaterialTextureTable>);
    static_assert(!std::is_move_assignable_v<MaterialTextureTable>);

    auto device = RHI::get_current_device();

    SystemTextures sys_textures;
    SystemSamplers sys_samplers;
    REQUIRE(sys_textures.init(device));
    REQUIRE(sys_samplers.init(device));
    SystemResources sys_resources{&sys_textures, &sys_samplers};

    auto make_tex_view = [&](GPUTexture& out_tex) -> GPUTextureView {
        GPUTextureDescriptor desc{};
        desc.label  = "mat_table_test_tex";
        desc.size   = GPUExtent3D{4, 4, 1};
        desc.format = GPUTextureFormat::RGBA8UNORM;
        desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        out_tex     = device.create_texture(desc);
        REQUIRE(out_tex.valid());
        auto view = out_tex.create_view();
        REQUIRE(view.valid());
        return view;
    };

    SUBCASE("Deferred slot reclamation waits frames_in_flight ticks before reuse")
    {
        ResourceRetire retire;
        retire.init(2u);

        MaterialTextureTable table;
        // capacity = 4 -> 3 built-in slots (0..2) + 1 user slot (3)
        REQUIRE(table.init(device, sys_resources, 4u, &retire));

        GPUTexture     tex1, tex2;
        GPUTextureView view1 = make_tex_view(tex1);
        GPUTextureView view2 = make_tex_view(tex2);

        const uint slot1 = table.register_texture(201u, view1.handle);
        CHECK_EQ(slot1, MaterialTextureTable::FIRST_USER_SLOT);

        table.unregister_texture(201u);
        CHECK_EQ(table.lookup(201u), MaterialTextureTable::INVALID_TEXTURE_INDEX);

        // Only 1 tick elapsed (frames_in_flight == 2): slot1 is still pending, so registering
        // a new texture triggers reserve() instead of reusing slot1 prematurely.
        table.tick();
        const uint slot2 = table.register_texture(202u, view2.handle);
        CHECK_NE(slot2, slot1);
        CHECK_EQ(table.capacity(), 8u);
        // Old GPUResourceTable from reserve() was retired via ResourceRetire
        CHECK_EQ(retire.get_queue<GPUResourceTable>().size(), 1u);

        // 2nd tick releases slot1 back into free_slots
        table.tick();
        retire.drain();

        view1.destroy();
        view2.destroy();
        tex1.destroy();
        tex2.destroy();
    }

    sys_samplers.shutdown();
    sys_textures.shutdown();
}

TEST_CASE("rendering::gpu_timeline_multi_queue" * doctest::description("Multi-queue GPUTimeline checkpoints, polling, and wait_all"))
{
    auto device = RHI::get_current_device();

    GPUTimeline timeline;

    auto cmd_gfx = device.create_command_buffer({.queue = GPUQueueType::DEFAULT});
    auto cmd_cmp = device.create_command_buffer({.queue = GPUQueueType::COMPUTE});
    auto cmd_xfr = device.create_command_buffer({.queue = GPUQueueType::TRANSFER});

    const ulong gfx_val = timeline.signal(device, cmd_gfx, GPUQueueType::DEFAULT);
    const ulong cmp_val = timeline.signal(device, cmd_cmp, GPUQueueType::COMPUTE);
    const ulong xfr_val = timeline.signal(device, cmd_xfr, GPUQueueType::TRANSFER);

    CHECK_EQ(gfx_val, 1u);
    CHECK_EQ(cmp_val, 1u);
    CHECK_EQ(xfr_val, 1u);
    CHECK_EQ(timeline.submitted(GPUQueueType::DEFAULT), 1u);
    CHECK_EQ(timeline.submitted(GPUQueueType::COMPUTE), 1u);
    CHECK_EQ(timeline.submitted(GPUQueueType::TRANSFER), 1u);
    CHECK_EQ(timeline.pending_checkpoints(), 3u);
    CHECK(!timeline.is_completed(GPUQueueType::COMPUTE, cmp_val));

    // Poll advances completed values (MockGPU fences report ready)
    timeline.poll();
    CHECK(timeline.is_completed(GPUQueueType::DEFAULT, gfx_val));
    CHECK(timeline.is_completed(GPUQueueType::COMPUTE, cmp_val));
    CHECK(timeline.is_completed(GPUQueueType::TRANSFER, xfr_val));
    CHECK_EQ(timeline.pending_checkpoints(), 0u);
}
