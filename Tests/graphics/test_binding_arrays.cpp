#include <doctest/doctest.h>
#include <Lyra/Graphics/RHITypes.h>

using namespace lyra;

namespace
{
    void test_sized_binding_arrays_on_device(GPUDevice& device)
    {
        REQUIRE(device.valid());

        // 1. Create resources to populate array slots
        GPUBufferDescriptor buf_desc{};
        buf_desc.label = "binding_array_buffer";
        buf_desc.size  = 256;
        buf_desc.usage = GPUBufferUsage::UNIFORM | GPUBufferUsage::COPY_DST;

        auto buf0 = device.create_buffer(buf_desc);
        auto buf1 = device.create_buffer(buf_desc);
        REQUIRE(buf0.valid());
        REQUIRE(buf1.valid());

        GPUSamplerDescriptor samp_desc{};
        samp_desc.label = "binding_array_sampler";
        auto samp0      = device.create_sampler(samp_desc);
        auto samp1      = device.create_sampler(samp_desc);
        REQUIRE(samp0.valid());
        REQUIRE(samp1.valid());

        GPUTextureDescriptor tex_desc{};
        tex_desc.label     = "binding_array_texture";
        tex_desc.dimension = GPUTextureDimension::x2D;
        tex_desc.size      = {64, 64, 1};
        tex_desc.format    = GPUTextureFormat::RGBA8UNORM;
        tex_desc.usage     = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;

        auto tex0 = device.create_texture(tex_desc);
        auto tex1 = device.create_texture(tex_desc);
        auto tex2 = device.create_texture(tex_desc);
        REQUIRE(tex0.valid());
        REQUIRE(tex1.valid());
        REQUIRE(tex2.valid());

        auto view0 = tex0.create_view();
        auto view1 = tex1.create_view();
        auto view2 = tex2.create_view();
        REQUIRE(view0.valid());
        REQUIRE(view1.valid());
        REQUIRE(view2.valid());

        // 2. Define layout with Sized Binding Arrays (count > 1)
        // Binding 0: Buffer array of size 2
        // Binding 1: Texture array of size 3
        // Binding 2: Sampler array of size 2
        Vector<GPUBindGroupLayoutEntry> layout_entries;
        layout_entries.resize(3);

        layout_entries[0].binding.index = 0;
        layout_entries[0].visibility    = GPUShaderStage::FRAGMENT | GPUShaderStage::COMPUTE;
        layout_entries[0].type          = GPUResourceType::BUFFER;
        layout_entries[0].buffer.type   = GPUBufferBindingType::UNIFORM;
        layout_entries[0].count         = 2; // Sized array of 2 buffers

        layout_entries[1].binding.index          = 1;
        layout_entries[1].visibility             = GPUShaderStage::FRAGMENT;
        layout_entries[1].type                   = GPUResourceType::TEXTURE;
        layout_entries[1].texture.sample_type    = GPUTextureSampleType::FLOAT;
        layout_entries[1].texture.view_dimension = GPUTextureViewDimension::x2D;
        layout_entries[1].count                  = 3; // Sized array of 3 textures

        layout_entries[2].binding.index = 2;
        layout_entries[2].visibility    = GPUShaderStage::FRAGMENT;
        layout_entries[2].type          = GPUResourceType::SAMPLER;
        layout_entries[2].sampler.type  = GPUSamplerBindingType::FILTERING;
        layout_entries[2].count         = 2; // Sized array of 2 samplers

        GPUBindGroupLayoutDescriptor layout_desc{};
        layout_desc.label   = "sized_binding_arrays_layout";
        layout_desc.entries = layout_entries;

        auto bgl = device.create_bind_group_layout(layout_desc);
        REQUIRE(bgl.valid());

        // 3. Create BindGroupHeap
        GPUBindGroupHeapDescriptor heap_desc{};
        heap_desc.label     = "test_heap";
        heap_desc.page_size = 65536;
        auto heap           = device.create_bind_group_heap(heap_desc);
        REQUIRE(heap.valid());

        // 4. Create GPUBindGroup with array indexed entries
        Vector<GPUBindGroupEntry> bg_entries;
        bg_entries.resize(7);

        // Buffers at binding 0, index 0 and 1
        bg_entries[0].binding       = 0;
        bg_entries[0].index         = 0;
        bg_entries[0].type          = GPUResourceType::BUFFER;
        bg_entries[0].buffer.buffer = buf0.handle;
        bg_entries[0].buffer.offset = 0;
        bg_entries[0].buffer.size   = 256;

        bg_entries[1].binding       = 0;
        bg_entries[1].index         = 1;
        bg_entries[1].type          = GPUResourceType::BUFFER;
        bg_entries[1].buffer.buffer = buf1.handle;
        bg_entries[1].buffer.offset = 0;
        bg_entries[1].buffer.size   = 256;

        // Textures at binding 1, indices 0, 1, 2
        bg_entries[2].binding = 1;
        bg_entries[2].index   = 0;
        bg_entries[2].type    = GPUResourceType::TEXTURE;
        bg_entries[2].texture = view0.handle;

        bg_entries[3].binding = 1;
        bg_entries[3].index   = 1;
        bg_entries[3].type    = GPUResourceType::TEXTURE;
        bg_entries[3].texture = view1.handle;

        bg_entries[4].binding = 1;
        bg_entries[4].index   = 2;
        bg_entries[4].type    = GPUResourceType::TEXTURE;
        bg_entries[4].texture = view2.handle;

        // Samplers at binding 2, indices 0, 1
        bg_entries[5].binding = 2;
        bg_entries[5].index   = 0;
        bg_entries[5].type    = GPUResourceType::SAMPLER;
        bg_entries[5].sampler = samp0.handle;

        bg_entries[6].binding = 2;
        bg_entries[6].index   = 1;
        bg_entries[6].type    = GPUResourceType::SAMPLER;
        bg_entries[6].sampler = samp1.handle;

        GPUBindGroupDescriptor bg_desc{};
        bg_desc.label   = "sized_binding_arrays_bg";
        bg_desc.layout  = bgl;
        bg_desc.heap    = heap;
        bg_desc.entries = bg_entries;

        auto bind_group = device.create_bind_group(bg_desc);
        REQUIRE(bind_group.valid());

        // 5. Command encoder validation
        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.label   = "cmd_buffer_binding_arrays";
        auto cmd_encoder = device.create_command_buffer(cmd_desc);
        REQUIRE(cmd_encoder.valid());

        cmd_encoder.set_bind_group(0, bind_group);
        cmd_encoder.submit();

        // 6. Cleanup
        bgl.destroy();
        heap.destroy();
        view0.destroy();
        view1.destroy();
        view2.destroy();
        tex0.destroy();
        tex1.destroy();
        tex2.destroy();
        samp0.destroy();
        samp1.destroy();
        buf0.destroy();
        buf1.destroy();
    }
} // namespace

TEST_CASE("graphics::sized_binding_arrays" * doctest::description("Sized Binding Arrays (WGSL binding_array<T, N> / W3C #822)"))
{
    SUBCASE("MockGPU Backend")
    {
        auto device = RHI::get_current_device();
        REQUIRE(device.valid());
        test_sized_binding_arrays_on_device(device);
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

        test_sized_binding_arrays_on_device(soft_device);

        rhi_soft.reset();
    }
}
