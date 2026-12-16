#include <doctest/doctest.h>
#include <cstring>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Graphics/RHIInterop.h>

using namespace lyra;

TEST_CASE("graphics::rhi_objects" * doctest::description("GPUBuffer, GPUTexture, GPUCommandBuffer with Null backend"))
{
    auto device = RHI::get_current_device();

    SUBCASE("GPUBuffer creation, mapping, and unmapping")
    {
        GPUBufferDescriptor desc{};
        desc.label = "mapping_buffer";
        desc.size  = 256;
        desc.usage = GPUBufferUsage::MAP_WRITE | GPUBufferUsage::COPY_SRC;

        auto buffer = device.create_buffer(desc);
        REQUIRE(buffer.valid());
        CHECK(buffer.size == 256);

        buffer.map(GPUMapMode::WRITE, 0, 256);
        CHECK(buffer.get_mapped_state() == GPUMapState::MAPPED);

        auto range = buffer.get_mapped_range();
        REQUIRE(range.data != nullptr);
        CHECK(range.size >= 256);

        // write test pattern
        const char test_data[] = "Hello Null RHI Graphics Backend!";
        std::memcpy(range.data, test_data, sizeof(test_data));

        buffer.unmap();
        CHECK(buffer.get_mapped_state() == GPUMapState::UNMAPPED);

        buffer.destroy();
    }

    SUBCASE("GPUCommandBuffer copy_buffer_to_buffer and submit")
    {
        constexpr usize BUFFER_SIZE = 512;

        GPUBufferDescriptor src_desc{};
        src_desc.label = "src_buffer";
        src_desc.size  = BUFFER_SIZE;
        src_desc.usage = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;

        GPUBufferDescriptor dst_desc{};
        dst_desc.label = "dst_buffer";
        dst_desc.size  = BUFFER_SIZE;
        dst_desc.usage = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;

        auto src_buffer = device.create_buffer(src_desc);
        auto dst_buffer = device.create_buffer(dst_desc);
        REQUIRE(src_buffer.valid());
        REQUIRE(dst_buffer.valid());

        // write source pattern
        src_buffer.map(GPUMapMode::WRITE, 0, BUFFER_SIZE);
        auto src_range = src_buffer.get_mapped_range();
        REQUIRE(src_range.data != nullptr);
        for (usize i = 0; i < BUFFER_SIZE; ++i) {
            static_cast<uint8_t*>(src_range.data)[i] = static_cast<uint8_t>(i & 0xFF);
        }
        src_buffer.unmap();

        // record and submit copy commands via GPUCommandBuffer
        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.label = "test_cmd_buffer";
        auto cmd       = device.create_command_buffer(cmd_desc);
        REQUIRE(cmd.valid());

        cmd.copy_buffer_to_buffer(src_buffer, 0, dst_buffer, 0, BUFFER_SIZE);
        cmd.submit();

        // read destination to verify mock copy succeeded
        dst_buffer.map(GPUMapMode::READ, 0, BUFFER_SIZE);
        auto dst_range = dst_buffer.get_mapped_range();
        REQUIRE(dst_range.data != nullptr);
        for (usize i = 0; i < BUFFER_SIZE; ++i) {
            CHECK(static_cast<uint8_t*>(dst_range.data)[i] == static_cast<uint8_t>(i & 0xFF));
        }
        dst_buffer.unmap();

        src_buffer.destroy();
        dst_buffer.destroy();
    }

    SUBCASE("GPUTexture, GPUTextureView, and GPUSampler creation")
    {
        GPUTextureDescriptor tex_desc{};
        tex_desc.label        = "test_texture";
        tex_desc.size         = GPUExtent3D{128, 128, 1};
        tex_desc.format       = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage        = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
        tex_desc.sample_count = 1;

        auto texture = device.create_texture(tex_desc);
        REQUIRE(texture.valid());

        GPUTextureViewDescriptor view_desc{};
        view_desc.label  = "test_texture_view";
        view_desc.format = GPUTextureFormat::RGBA8UNORM;
        auto view        = texture.create_view(view_desc);
        REQUIRE(view.valid());

        GPUSamplerDescriptor samp_desc{};
        samp_desc.label      = "test_sampler";
        samp_desc.min_filter = GPUFilterMode::LINEAR;
        samp_desc.mag_filter = GPUFilterMode::LINEAR;
        auto sampler         = device.create_sampler(samp_desc);
        REQUIRE(sampler.valid());

        sampler.destroy();
        view.destroy();
        texture.destroy();
    }

    SUBCASE("GPUFence signal and wait")
    {
        auto fence = device.create_fence();
        REQUIRE(fence.valid());

        fence.wait();
        fence.destroy();
    }

    SUBCASE("GPUBindGroupHeap and GPUBindGroupLayout creation")
    {
        GPUBindGroupHeapDescriptor heap_desc{};
        heap_desc.page_size = 16;
        auto heap           = device.create_bind_group_heap(heap_desc);
        REQUIRE(heap.valid());

        Array<GPUBindGroupLayoutEntry, 1> layout_entries{};
        layout_entries[0].binding     = {0, 0};
        layout_entries[0].type        = GPUResourceType::BUFFER;
        layout_entries[0].visibility  = GPUShaderStage::VERTEX;
        layout_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

        GPUBindGroupLayoutDescriptor layout_desc{};
        layout_desc.entries = layout_entries;
        auto blayout        = device.create_bind_group_layout(layout_desc);
        REQUIRE(blayout.valid());

        blayout.destroy();
        heap.destroy();
    }

    SUBCASE("GPUCommandBuffer multi-queue and burst allocation")
    {
        Vector<GPUCommandBuffer> cmds;
        cmds.reserve(32);

        for (usize i = 0; i < 32; ++i) {
            GPUCommandBufferDescriptor cdesc{};
            cdesc.queue = (i % 2 == 0) ? GPUQueueType::DEFAULT : GPUQueueType::TRANSFER;
            auto cmd    = device.create_command_buffer(cdesc);
            REQUIRE(cmd.valid());
            cmds.push_back(cmd);
        }

        for (auto& cmd : cmds) {
            cmd.submit();
        }

        device.wait();
    }

    SUBCASE("GPUCommandBuffer multi-frame recycling lifecycle")
    {
        for (int frame = 0; frame < 16; ++frame) {
            RHI::new_frame();

            GPUCommandBufferDescriptor cdesc_default{};
            cdesc_default.queue = GPUQueueType::DEFAULT;
            auto cmd1           = device.create_command_buffer(cdesc_default);
            REQUIRE(cmd1.valid());

            auto cmd2 = device.create_command_buffer(cdesc_default);
            REQUIRE(cmd2.valid());

            GPUCommandBufferDescriptor cdesc_xfer{};
            cdesc_xfer.queue = GPUQueueType::TRANSFER;
            auto cmd3        = device.create_command_buffer(cdesc_xfer);
            REQUIRE(cmd3.valid());

            cmd1.submit();
            cmd2.submit();
            cmd3.submit();

            RHI::end_frame();
        }

        device.wait();
    }

    SUBCASE("GPUBindGroupHeap multi-pool suballocation and multi-heap isolation")
    {
        GPUBindGroupHeapDescriptor heap_desc1{};
        heap_desc1.page_size = 4;
        auto heap1           = device.create_bind_group_heap(heap_desc1);
        REQUIRE(heap1.valid());

        GPUBindGroupHeapDescriptor heap_desc2{};
        heap_desc2.page_size = 8;
        auto heap2           = device.create_bind_group_heap(heap_desc2);
        REQUIRE(heap2.valid());

        // create layout with buffer and sampler
        Array<GPUBindGroupLayoutEntry, 2> layout_entries{};
        layout_entries[0].binding     = {0, 0};
        layout_entries[0].type        = GPUResourceType::BUFFER;
        layout_entries[0].visibility  = GPUShaderStage::VERTEX;
        layout_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

        layout_entries[1].binding      = {1, 0};
        layout_entries[1].type         = GPUResourceType::SAMPLER;
        layout_entries[1].visibility   = GPUShaderStage::FRAGMENT;
        layout_entries[1].sampler.type = GPUSamplerBindingType::FILTERING;

        GPUBindGroupLayoutDescriptor layout_desc{};
        layout_desc.entries = layout_entries;
        auto blayout        = device.create_bind_group_layout(layout_desc);
        REQUIRE(blayout.valid());

        GPUBufferDescriptor bdesc{};
        bdesc.label  = "bg_test_buf";
        bdesc.size   = 256;
        bdesc.usage  = GPUBufferUsage::UNIFORM;
        auto ubuffer = device.create_buffer(bdesc);
        REQUIRE(ubuffer.valid());

        GPUSamplerDescriptor sdesc{};
        sdesc.label  = "bg_test_samp";
        auto sampler = device.create_sampler(sdesc);
        REQUIRE(sampler.valid());

        Array<GPUBindGroupEntry, 2> bg_entries{};
        bg_entries[0].binding       = 0;
        bg_entries[0].type          = GPUResourceType::BUFFER;
        bg_entries[0].buffer.buffer = ubuffer;
        bg_entries[0].buffer.offset = 0;
        bg_entries[0].buffer.size   = 256;

        bg_entries[1].binding = 1;
        bg_entries[1].type    = GPUResourceType::SAMPLER;
        bg_entries[1].sampler = sampler;

        GPUBindGroupDescriptor bg_desc1{};
        bg_desc1.heap    = heap1;
        bg_desc1.layout  = blayout;
        bg_desc1.entries = bg_entries;

        GPUBindGroupDescriptor bg_desc2{};
        bg_desc2.heap    = heap2;
        bg_desc2.layout  = blayout;
        bg_desc2.entries = bg_entries;

        // allocate 32 bind groups on heap1 (page_size = 4 -> forces at least 8 pools)
        Vector<GPUBindGroup> g1, g2;
        for (usize i = 0; i < 32; ++i) {
            auto bg1 = device.create_bind_group(bg_desc1);
            REQUIRE(bg1.valid());
            g1.push_back(bg1);
        }

        // allocate 16 bind groups on heap2
        for (usize i = 0; i < 16; ++i) {
            auto bg2 = device.create_bind_group(bg_desc2);
            REQUIRE(bg2.valid());
            g2.push_back(bg2);
        }

        // destroy heap1, verify heap2 continues to allocate properly
        heap1.destroy();

        for (usize i = 0; i < 8; ++i) {
            auto bg2 = device.create_bind_group(bg_desc2);
            REQUIRE(bg2.valid());
            g2.push_back(bg2);
        }

        blayout.destroy();
        ubuffer.destroy();
        sampler.destroy();
        heap2.destroy();
    }

    SUBCASE("GPUBindGroup with mixed resource types")
    {
        GPUBindGroupHeapDescriptor heap_desc{};
        heap_desc.page_size = 4;
        auto heap           = device.create_bind_group_heap(heap_desc);
        REQUIRE(heap.valid());

        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "mixed_bg_texture";
        tex_desc.size   = GPUExtent3D{16, 16, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        auto texture    = device.create_texture(tex_desc);
        REQUIRE(texture.valid());

        GPUTextureViewDescriptor view_desc{};
        view_desc.label  = "mixed_bg_view";
        view_desc.format = GPUTextureFormat::RGBA8UNORM;
        auto texview     = texture.create_view(view_desc);
        REQUIRE(texview.valid());

        GPUSamplerDescriptor samp_desc{};
        samp_desc.label = "mixed_bg_sampler";
        auto sampler    = device.create_sampler(samp_desc);
        REQUIRE(sampler.valid());

        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "mixed_bg_buffer";
        buf_desc.size  = 256;
        buf_desc.usage = GPUBufferUsage::UNIFORM;
        auto buffer    = device.create_buffer(buf_desc);
        REQUIRE(buffer.valid());

        Array<GPUBindGroupLayoutEntry, 3> layout_entries{};
        layout_entries[0].binding     = {0, 0};
        layout_entries[0].type        = GPUResourceType::BUFFER;
        layout_entries[0].visibility  = GPUShaderStage::VERTEX;
        layout_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;

        layout_entries[1].binding             = {1, 0};
        layout_entries[1].type                = GPUResourceType::TEXTURE;
        layout_entries[1].visibility          = GPUShaderStage::FRAGMENT;
        layout_entries[1].texture.sample_type = GPUTextureSampleType::FLOAT;

        layout_entries[2].binding      = {2, 0};
        layout_entries[2].type         = GPUResourceType::SAMPLER;
        layout_entries[2].visibility   = GPUShaderStage::FRAGMENT;
        layout_entries[2].sampler.type = GPUSamplerBindingType::FILTERING;

        GPUBindGroupLayoutDescriptor layout_desc{};
        layout_desc.entries = layout_entries;
        auto blayout        = device.create_bind_group_layout(layout_desc);
        REQUIRE(blayout.valid());

        Array<GPUBindGroupEntry, 3> bg_entries{};
        bg_entries[0].binding       = 0;
        bg_entries[0].type          = GPUResourceType::BUFFER;
        bg_entries[0].buffer.buffer = buffer;
        bg_entries[0].buffer.offset = 0;
        bg_entries[0].buffer.size   = 256;

        bg_entries[1].binding = 1;
        bg_entries[1].type    = GPUResourceType::TEXTURE;
        bg_entries[1].texture = texview;

        bg_entries[2].binding = 2;
        bg_entries[2].type    = GPUResourceType::SAMPLER;
        bg_entries[2].sampler = sampler;

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.heap    = heap;
        bg_desc.layout  = blayout;
        bg_desc.entries = bg_entries;

        for (usize i = 0; i < 16; ++i) {
            auto bg = device.create_bind_group(bg_desc);
            REQUIRE(bg.valid());
        }

        blayout.destroy();
        buffer.destroy();
        sampler.destroy();
        texview.destroy();
        texture.destroy();
        heap.destroy();
    }

    SUBCASE("GPUBindGroupHeap descriptor-type exhaustion and reset lifecycle")
    {
        GPUBindGroupHeapDescriptor heap_desc{};
        heap_desc.label     = "exhaustion_reset_heap";
        heap_desc.page_size = 2;
        auto heap           = device.create_bind_group_heap(heap_desc);
        REQUIRE(heap.valid());

        GPUTextureDescriptor tex_desc{};
        tex_desc.label  = "exhaustion_test_texture";
        tex_desc.size   = GPUExtent3D{16, 16, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        auto texture    = device.create_texture(tex_desc);
        REQUIRE(texture.valid());

        GPUTextureViewDescriptor view_desc{};
        view_desc.label  = "exhaustion_test_view";
        view_desc.format = GPUTextureFormat::RGBA8UNORM;
        auto texview     = texture.create_view(view_desc);
        REQUIRE(texview.valid());

        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "exhaustion_test_buffer";
        buf_desc.size  = 256;
        buf_desc.usage = GPUBufferUsage::UNIFORM;
        auto buffer    = device.create_buffer(buf_desc);
        REQUIRE(buffer.valid());

        // Layout with a bounded texture array (count = 4) and 2 uniform buffers.
        // With page_size = 2, each pool page needs at least 8 SAMPLED_IMAGE and 4 UNIFORM_BUFFER descriptors.
        Array<GPUBindGroupLayoutEntry, 2> layout_entries{};
        layout_entries[0].binding     = {0, 0};
        layout_entries[0].type        = GPUResourceType::BUFFER;
        layout_entries[0].visibility  = GPUShaderStage::VERTEX;
        layout_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;
        layout_entries[0].count       = 2;

        layout_entries[1].binding                = {1, 0};
        layout_entries[1].type                   = GPUResourceType::TEXTURE;
        layout_entries[1].visibility             = GPUShaderStage::FRAGMENT;
        layout_entries[1].texture.sample_type    = GPUTextureSampleType::FLOAT;
        layout_entries[1].texture.view_dimension = GPUTextureViewDimension::x2D;
        layout_entries[1].count                  = 4;

        GPUBindGroupLayoutDescriptor layout_desc{};
        layout_desc.label   = "exhaustion_test_layout";
        layout_desc.entries = layout_entries;
        auto blayout        = device.create_bind_group_layout(layout_desc);
        REQUIRE(blayout.valid());

        Array<GPUBindGroupEntry, 6> bg_entries{};
        for (uint i = 0; i < 2; ++i) {
            bg_entries[i].binding       = 0;
            bg_entries[i].index         = i;
            bg_entries[i].type          = GPUResourceType::BUFFER;
            bg_entries[i].buffer.buffer = buffer.handle;
            bg_entries[i].buffer.offset = 0;
            bg_entries[i].buffer.size   = 256;
        }
        for (uint i = 0; i < 4; ++i) {
            bg_entries[2 + i].binding = 1;
            bg_entries[2 + i].index   = i;
            bg_entries[2 + i].type    = GPUResourceType::TEXTURE;
            bg_entries[2 + i].texture = texview.handle;
        }

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.heap    = heap;
        bg_desc.layout  = blayout;
        bg_desc.entries = bg_entries;

        // Allocate 6 bind groups per cycle across 3 reset cycles (forces >= 3 pool pages per cycle).
        for (usize cycle = 0; cycle < 3; ++cycle) {
            for (usize i = 0; i < 6; ++i) {
                auto bg = device.create_bind_group(bg_desc);
                REQUIRE(bg.valid());
            }
            heap.reset();
        }

        blayout.destroy();
        buffer.destroy();
        texview.destroy();
        texture.destroy();
        heap.destroy();
    }
}

TEST_CASE("graphics::multi_backend" * doctest::description("Verify concurrent multiple backends and packed handle routing"))
{
    auto& mock_device = RHI::get_current_device();
    REQUIRE(mock_device.valid());
    CHECK(mock_device.rhi == 0);

    GPUBufferDescriptor mock_buf_desc{};
    mock_buf_desc.label = "mock_buf";
    mock_buf_desc.size  = 256;
    mock_buf_desc.usage = GPUBufferUsage::MAP_WRITE | GPUBufferUsage::COPY_SRC;

    auto mock_buffer = mock_device.create_buffer(mock_buf_desc);
    REQUIRE(mock_buffer.valid());
    CHECK(mock_buffer.handle.rhi() == 0);

    // Initialize a second backend (SoftGPU) concurrently
    RHIDescriptor soft_desc{};
    soft_desc.backend = RHIBackend::SOFTGPU;
    auto rhi_soft     = RHI::init(soft_desc);
    REQUIRE(rhi_soft != nullptr);
    uint soft_rhi = rhi_soft->id;
    CHECK(soft_rhi != 0);

    auto soft_adapter = rhi_soft->request_adapter({});
    auto soft_device  = soft_adapter.request_device({});
    REQUIRE(soft_device.valid());
    CHECK(soft_device.rhi == soft_rhi);

    GPUBufferDescriptor soft_buf_desc{};
    soft_buf_desc.label = "soft_buf";
    soft_buf_desc.size  = 512;
    soft_buf_desc.usage = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;

    auto soft_buffer = soft_device.create_buffer(soft_buf_desc);
    REQUIRE(soft_buffer.valid());
    CHECK(soft_buffer.handle.rhi() == soft_rhi);
    CHECK(soft_buffer.size == 512);

    // Verify both buffers operate independently on their respective backends
    mock_buffer.destroy();
    CHECK_FALSE(mock_buffer.valid());

    soft_buffer.destroy();
    CHECK_FALSE(soft_buffer.valid());

    // Destroy the second backend
    rhi_soft.reset();

    // Verify loading custom backend via StringView
    auto rhi_custom = RHI::init("lyra-softgpu");
    REQUIRE(rhi_custom != nullptr);
    CHECK(rhi_custom->backend == RHIBackend::CUSTOM);
    CHECK(rhi_custom->custom_backend == "lyra-softgpu");
    auto custom_adapter = rhi_custom->request_adapter({});
    auto custom_device  = custom_adapter.request_device({});
    REQUIRE(custom_device.valid());
    CHECK(custom_device.rhi == rhi_custom->id);

    auto custom_buffer = custom_device.create_buffer(soft_buf_desc);
    REQUIRE(custom_buffer.valid());
    CHECK(custom_buffer.handle.rhi() == rhi_custom->id);
    custom_buffer.destroy();
    CHECK_FALSE(custom_buffer.valid());

    rhi_custom.reset();

    // Verify backend 0 (MockGPU) is still active and functional
    auto mock_buffer2 = mock_device.create_buffer(mock_buf_desc);
    REQUIRE(mock_buffer2.valid());
    CHECK(mock_buffer2.handle.rhi() == 0);
    mock_buffer2.destroy();
}

TEST_CASE("graphics::rhi_interop" * doctest::description("RHIInterop native handle retrieval"))
{
    SUBCASE("MockGPU does not expose native interop")
    {
        auto* api = RHI::api(0u);
        REQUIRE(api != nullptr);
        CHECK(api->get_interop == nullptr);
    }

    auto verify_backend_interop = [](RHIBackend backend) {
        RHIDescriptor rhi_desc{};
        rhi_desc.backend = backend;
        auto rhi         = RHI::init(rhi_desc);
        if (!rhi) return;

        auto adapter = rhi->request_adapter({});
        auto device  = adapter.request_device({});
        if (!device.valid()) return;

        auto* api = RHI::api(rhi->id);
        REQUIRE(api != nullptr);
        REQUIRE(api->get_interop != nullptr);

        RHIInterop interop{};
        REQUIRE(api->get_interop(interop));
        CHECK(interop.adapter != nullptr);
        CHECK(interop.device != nullptr);
        REQUIRE(interop.get_buffer != nullptr);
        REQUIRE(interop.get_texture != nullptr);
        REQUIRE(interop.get_command_buffer != nullptr);

        CHECK(interop.get_buffer(GPUBufferHandle{}) == nullptr);
        CHECK(interop.get_texture(GPUTextureHandle{}) == nullptr);
        CHECK(interop.get_command_buffer(GPUCommandEncoderHandle{}) == nullptr);

        GPUBufferDescriptor buf_desc{};
        buf_desc.size  = 256;
        buf_desc.usage = GPUBufferUsage::STORAGE;
        auto buf       = device.create_buffer(buf_desc);
        REQUIRE(buf.valid());
        CHECK(interop.get_buffer(buf.handle) != nullptr);
        buf.destroy();

        GPUTextureDescriptor tex_desc{};
        tex_desc.size   = {16, 16, 1};
        tex_desc.format = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
        auto tex        = device.create_texture(tex_desc);
        REQUIRE(tex.valid());
        CHECK(interop.get_texture(tex.handle) != nullptr);
        tex.destroy();

        auto cmd = device.create_command_buffer({});
        REQUIRE(cmd.valid());
        CHECK(interop.get_command_buffer(cmd.handle) != nullptr);
        cmd.submit();
    };

#if defined(__APPLE__)
    SUBCASE("Metal exposes native interop")
    {
        verify_backend_interop(RHIBackend::METAL);
    }
#endif
}

TEST_CASE("graphics::vulkan_descriptor_pool_lifecycle" * doctest::description("Vulkan descriptor pool exhaustion and reset lifecycle"))
{
    RHIDescriptor rhi_desc{};
    rhi_desc.backend = RHIBackend::VULKAN;
    rhi_desc.flags   = RHIFlag::DEBUG;
    auto rhi         = RHI::init(rhi_desc);
    if (!rhi) return;

    auto adapter = rhi->request_adapter({});
    auto device  = adapter.request_device({});
    if (!device.valid()) return;

    GPUBindGroupHeapDescriptor heap_desc{};
    heap_desc.label     = "vk_exhaustion_reset_heap";
    heap_desc.page_size = 2;
    auto heap           = device.create_bind_group_heap(heap_desc);
    REQUIRE(heap.valid());

    GPUTextureDescriptor tex_desc{};
    tex_desc.label  = "vk_exhaustion_test_texture";
    tex_desc.size   = GPUExtent3D{16, 16, 1};
    tex_desc.format = GPUTextureFormat::RGBA8UNORM;
    tex_desc.usage  = GPUTextureUsage::TEXTURE_BINDING;
    auto texture    = device.create_texture(tex_desc);
    REQUIRE(texture.valid());

    GPUTextureViewDescriptor view_desc{};
    view_desc.label  = "vk_exhaustion_test_view";
    view_desc.format = GPUTextureFormat::RGBA8UNORM;
    auto texview     = texture.create_view(view_desc);
    REQUIRE(texview.valid());

    GPUBufferDescriptor buf_desc{};
    buf_desc.label = "vk_exhaustion_test_buffer";
    buf_desc.size  = 256;
    buf_desc.usage = GPUBufferUsage::UNIFORM;
    auto buffer    = device.create_buffer(buf_desc);
    REQUIRE(buffer.valid());

    // Layout with 2 uniform buffers and a bounded array of 4 textures.
    Array<GPUBindGroupLayoutEntry, 2> layout_entries{};
    layout_entries[0].binding     = {0, 0};
    layout_entries[0].type        = GPUResourceType::BUFFER;
    layout_entries[0].visibility  = GPUShaderStage::VERTEX;
    layout_entries[0].buffer.type = GPUBufferBindingType::UNIFORM;
    layout_entries[0].count       = 2;

    layout_entries[1].binding                = {1, 0};
    layout_entries[1].type                   = GPUResourceType::TEXTURE;
    layout_entries[1].visibility             = GPUShaderStage::FRAGMENT;
    layout_entries[1].texture.sample_type    = GPUTextureSampleType::FLOAT;
    layout_entries[1].texture.view_dimension = GPUTextureViewDimension::x2D;
    layout_entries[1].count                  = 4;

    GPUBindGroupLayoutDescriptor layout_desc{};
    layout_desc.label   = "vk_exhaustion_test_layout";
    layout_desc.entries = layout_entries;
    auto blayout        = device.create_bind_group_layout(layout_desc);
    REQUIRE(blayout.valid());

    Array<GPUBindGroupEntry, 6> bg_entries{};
    for (uint i = 0; i < 2; ++i) {
        bg_entries[i].binding       = 0;
        bg_entries[i].index         = i;
        bg_entries[i].type          = GPUResourceType::BUFFER;
        bg_entries[i].buffer.buffer = buffer.handle;
        bg_entries[i].buffer.offset = 0;
        bg_entries[i].buffer.size   = 256;
    }
    for (uint i = 0; i < 4; ++i) {
        bg_entries[2 + i].binding = 1;
        bg_entries[2 + i].index   = i;
        bg_entries[2 + i].type    = GPUResourceType::TEXTURE;
        bg_entries[2 + i].texture = texview.handle;
    }

    GPUBindGroupDescriptor bg_desc{};
    bg_desc.heap    = heap;
    bg_desc.layout  = blayout;
    bg_desc.entries = bg_entries;

    // Allocate 6 bind groups per cycle across 3 reset cycles (forces >= 3 pool pages per cycle).
    for (usize cycle = 0; cycle < 3; ++cycle) {
        for (usize i = 0; i < 6; ++i) {
            auto bg = device.create_bind_group(bg_desc);
            REQUIRE(bg.valid());
        }
        heap.reset();
    }

    blayout.destroy();
    buffer.destroy();
    texview.destroy();
    texture.destroy();
    heap.destroy();
}
