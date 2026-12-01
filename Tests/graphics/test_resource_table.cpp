#include <doctest/doctest.h>
#include <Lyra/Graphics/RHITypes.h>

using namespace lyra;

namespace
{
    void test_resource_table_on_device(GPUDevice& device)
    {
        REQUIRE(device.valid());

        // 1. Create resources for table insertion
        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "table_test_buffer";
        buf_desc.size  = 1024;
        buf_desc.usage = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST;

        auto buf0 = device.create_buffer(buf_desc);
        REQUIRE(buf0.valid());

        GPUSamplerDescriptor samp_desc{};
        samp_desc.label = "table_test_sampler";
        auto samp0      = device.create_sampler(samp_desc);
        REQUIRE(samp0.valid());

        GPUTextureDescriptor tex_desc{};
        tex_desc.label     = "table_test_texture";
        tex_desc.dimension = GPUTextureDimension::x2D;
        tex_desc.size      = {128, 128, 1};
        tex_desc.format    = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage     = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;

        auto tex0 = device.create_texture(tex_desc);
        auto tex1 = device.create_texture(tex_desc);
        REQUIRE(tex0.valid());
        REQUIRE(tex1.valid());

        auto view0 = tex0.create_view();
        auto view1 = tex1.create_view();
        REQUIRE(view0.valid());
        REQUIRE(view1.valid());

        // 2. Create GPUResourceTable (Bindless Resource Table: W3C #380 / Dawn ResourceTable)
        GPUResourceTableDescriptor table_desc{};
        table_desc.label = "global_bindless_table";
        table_desc.size  = 2048;

        auto table = device.create_resource_table(table_desc);
        REQUIRE(table.valid());
        CHECK(table.size == 2048);

        // 3. Dynamic sparse insertion via table.update()
        Vector<GPUResourceTableEntry> initial_entries;
        initial_entries.resize(3);

        // Entry at sparse index 0: Buffer
        initial_entries[0].index         = 0;
        initial_entries[0].type          = GPUResourceType::BUFFER;
        initial_entries[0].buffer.buffer = buf0.handle;
        initial_entries[0].buffer.offset = 0;
        initial_entries[0].buffer.size   = 1024;

        // Entry at sparse index 16: Texture
        initial_entries[1].index   = 16;
        initial_entries[1].type    = GPUResourceType::TEXTURE;
        initial_entries[1].texture = view0.handle;

        // Entry at sparse index 128: Sampler
        initial_entries[2].index   = 128;
        initial_entries[2].type    = GPUResourceType::SAMPLER;
        initial_entries[2].sampler = samp0.handle;

        table.update(initial_entries);

        // 4. Dynamic update/replacement at index 16 (replacing view0 with view1)
        Vector<GPUResourceTableEntry> update_entries;
        update_entries.resize(1);
        update_entries[0].index   = 16;
        update_entries[0].type    = GPUResourceType::TEXTURE;
        update_entries[0].texture = view1.handle;

        table.update(update_entries);

        // 5. Command encoder binding
        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.label   = "cmd_buffer_resource_table";
        auto cmd_encoder = device.create_command_buffer(cmd_desc);
        REQUIRE(cmd_encoder.valid());

        cmd_encoder.set_resource_table(0, table);
        cmd_encoder.submit();

        // 6. Test second concurrent resource table
        GPUResourceTableDescriptor second_table_desc{};
        second_table_desc.label = "second_table";
        second_table_desc.size  = 512;

        auto second_table = device.create_resource_table(second_table_desc);
        REQUIRE(second_table.valid());
        CHECK(second_table.size == 512);

        second_table.destroy();
        CHECK_FALSE(second_table.valid());

        // 7. Cleanup
        table.destroy();
        CHECK_FALSE(table.valid());

        view0.destroy();
        view1.destroy();
        tex0.destroy();
        tex1.destroy();
        samp0.destroy();
        buf0.destroy();
    }
} // namespace

TEST_CASE("graphics::resource_table" * doctest::description("Dedicated GPUResourceTable (Dawn ResourceTable / W3C #380)"))
{
    SUBCASE("MockGPU Backend")
    {
        auto device = RHI::get_current_device();
        REQUIRE(device.valid());
        test_resource_table_on_device(device);
    }

    SUBCASE("SoftGPU Backend")
    {
        RHIDescriptor soft_desc{};
        soft_desc.backend = RHIBackend::SOFTGPU;
        auto rhi_soft     = RHI::init(soft_desc);
        REQUIRE(rhi_soft != nullptr);

        auto soft_adapter = rhi_soft->request_adapter({});
        auto soft_device  = soft_adapter.request_device({});
        REQUIRE(soft_device.valid());

        test_resource_table_on_device(soft_device);

        rhi_soft.reset();
    }
}
