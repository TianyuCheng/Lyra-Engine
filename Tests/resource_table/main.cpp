#include "helper.h"

CString resource_table_program = R"""(
struct VertexInput
{
    float3 position : POSITION;
    float2 texcoord : TEXCOORD0;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
};

struct Camera
{
    float4x4 proj;
    float4x4 view;
};

struct Params
{
    ConstantBuffer<Camera> camera;
    Texture2D<float4>      texture;
    SamplerState           sampler;
};

ParameterBlock<Params> params;

[shader("vertex")]
VertexOutput vsmain(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position, 1.0);
    output.texcoord = input.texcoord;
    return output;
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target
{
    return params.texture.Sample(params.sampler, input.texcoord);
}
)""";

struct ResourceTableApp : public TestApp
{
    Uniform              uniform;
    Geometry             geometry;
    SimpleTexture2D      texture;
    GPUSampler           sampler;
    GPUResourceTable     resource_table;
    GPUBindGroup         bind_group;
    SimpleRenderPipeline pipeline;

    explicit ResourceTableApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        setup_buffers();
        setup_sampler();
        setup_texture();
        setup_resource_table();
        setup_pipeline();
        setup_descriptors();
    }

    void setup_buffers()
    {
        uint  width  = desc.width;
        uint  height = desc.height;
        float fovy   = 1.05f;
        float aspect = float(width) / float(height);

        geometry = Geometry::create_fullscreen();
        uniform  = Uniform::create(fovy, aspect, glm::vec3(0.0, 0.0, 3.0));
    }

    void setup_sampler()
    {
        auto& device = RHI::get_current_device();

        sampler = execute([&] {
            auto desc           = GPUSamplerDescriptor{};
            desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
            desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
            desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
            desc.lod_max_clamp  = 1.0f;
            desc.lod_min_clamp  = 0.0f;
            desc.compare_enable = false;
            desc.compare        = GPUCompareFunction::ALWAYS;
            desc.min_filter     = GPUFilterMode::NEAREST;
            desc.mag_filter     = GPUFilterMode::NEAREST;
            desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
            desc.max_anisotropy = 1;
            desc.label          = "sampler";
            return device.create_sampler(desc);
        });
    }

    void setup_texture()
    {
        texture = SimpleTexture2D::gradient(4, 4);
        texture.upload();
    }

    void setup_resource_table()
    {
        auto& device = RHI::get_current_device();

        GPUResourceTableDescriptor table_desc{};
        table_desc.label = "rhi_resource_table";
        table_desc.size  = 16;

        resource_table = device.create_resource_table(table_desc);
        REQUIRE(resource_table.valid());

        Array<GPUResourceTableEntry, 2> entries{};
        entries[0].index   = 0;
        entries[0].type    = GPUResourceType::TEXTURE;
        entries[0].texture = texture.view.handle;

        entries[1].index   = 1;
        entries[1].type    = GPUResourceType::SAMPLER;
        entries[1].sampler = sampler.handle;

        resource_table.update(entries);
    }

    void setup_pipeline()
    {
        auto& device = RHI::get_current_device();

        auto module = execute([&]() {
            auto desc   = CompileDescriptor{};
            desc.module = "test_resource_table";
            desc.path   = "test_resource_table.slang";
            desc.source = resource_table_program;
            return compiler->compile(desc);
        });

        auto reflection = compiler->reflect({
            {*module, "vsmain"},
            {*module, "fsmain"},
        });

        pipeline.vstride = sizeof(Vertex);
        pipeline.attributes.push_back({"position", offsetof(Vertex, position)});
        pipeline.attributes.push_back({"texcoord", offsetof(Vertex, uv)});
        pipeline.init_color_state(get_backbuffer_format());
        pipeline.init_vshader(device, module->get(), "vsmain");
        pipeline.init_fshader(device, module->get(), "fsmain");
        pipeline.init_playout(device, reflection->get());
        pipeline.init_pipeline(device, reflection->get());
    }

    void setup_descriptors()
    {
        auto device = RHI::get_current_device();

        bind_group = execute([&]() {
            Array<GPUBindGroupEntry, 3> entries;

            // camera
            {
                auto& entry         = entries.at(0);
                entry.type          = GPUResourceType::BUFFER;
                entry.binding       = 0;
                entry.buffer.buffer = uniform.ubuffer;
                entry.buffer.offset = 0;
                entry.buffer.size   = 0;
            }

            // texture
            {
                auto& entry   = entries.at(1);
                entry.type    = GPUResourceType::TEXTURE;
                entry.binding = 1;
                entry.texture = texture.view;
            }

            // sampler
            {
                auto& entry   = entries.at(2);
                entry.type    = GPUResourceType::SAMPLER;
                entry.binding = 2;
                entry.sampler = sampler;
            }

            auto desc    = GPUBindGroupDescriptor{};
            desc.heap    = bheap;
            desc.layout  = pipeline.blayouts.at(0);
            desc.entries = entries;
            return device.create_bind_group(desc);
        });
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        auto& device = RHI::get_current_device();

        auto command = execute([&]() {
            auto desc  = GPUCommandBufferDescriptor{};
            desc.queue = GPUQueueType::DEFAULT;
            return device.create_command_buffer(desc);
        });

        auto color_attachment        = GPURenderPassColorAttachment{};
        color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 0.0f};
        color_attachment.load_op     = GPULoadOp::CLEAR;
        color_attachment.store_op    = GPUStoreOp::STORE;
        color_attachment.view        = backbuffer.view;

        auto render_pass                     = GPURenderPassDescriptor{};
        render_pass.color_attachments        = color_attachment;
        render_pass.depth_stencil_attachment = {};

        if (desc.window) {
            command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
            command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
        }

        command.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), color_attachment_texture_state()));
        command.begin_render_pass(render_pass);
        command.set_viewport(0, 0, static_cast<float>(desc.width), static_cast<float>(desc.height));
        command.set_scissor_rect(0, 0, desc.width, desc.height);
        command.set_pipeline(pipeline.pipeline);
        command.set_vertex_buffer(0, geometry.vbuffer);
        command.set_index_buffer(geometry.ibuffer, GPUIndexFormat::UINT32);

        // Bind resource table to command encoder
        command.set_resource_table(0, resource_table);

        command.set_bind_group(0, bind_group);
        command.draw_indexed(6, 1, 0, 0, 0);
        command.end_render_pass();
        postprocessing(command, backbuffer.texture);
        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::resource_table" * doctest::description("Rendering with GPUResourceTable binding."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    ResourceTableApp(desc).run();
}
#endif

#if defined(_WIN32)
TEST_CASE("rhi::d3d12::resource_table" * doctest::description("Rendering with GPUResourceTable binding."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    ResourceTableApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::resource_table" * doctest::description("Rendering with GPUResourceTable binding."))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    ResourceTableApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::resource_table" * doctest::description("Rendering with GPUResourceTable binding."))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    ResourceTableApp(desc).run();
}
