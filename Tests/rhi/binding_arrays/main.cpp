#include "helper.h"

CString binding_arrays_program = R"""(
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
    SamplerState           sampler;
    Texture2D<float4>      textures[4];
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
    uint idx = 0;
    if (input.texcoord.x >= 0.5 && input.texcoord.y < 0.5) idx = 1;
    else if (input.texcoord.x < 0.5 && input.texcoord.y >= 0.5) idx = 2;
    else if (input.texcoord.x >= 0.5 && input.texcoord.y >= 0.5) idx = 3;

    return params.textures[idx].Sample(params.sampler, input.texcoord);
}
)""";

struct BindingArraysApp : public TestApp
{
    Uniform              uniform;
    Geometry             geometry;
    SimpleTexture2D      textures[4];
    GPUSampler           sampler;
    GPUBindGroup         bind_group;
    SimpleRenderPipeline pipeline;

    explicit BindingArraysApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        setup_buffers();
        setup_sampler();
        setup_textures();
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

    auto create_solid_texture(uint width, uint height, uint color_rgba) -> SimpleTexture2D
    {
        SimpleTexture2D tex;
        auto&           adapter = RHI::get_current_adapter();
        auto&           device  = RHI::get_current_device();

        uint row_pitch = align(
            static_cast<uint>(width * sizeof(uint)),
            adapter.properties.texture_row_pitch_alignment);

        uint texels_per_row = row_pitch / sizeof(uint);

        tex.width  = width;
        tex.height = height;

        tex.buffer = execute([&] {
            auto desc  = GPUBufferDescriptor{};
            desc.size  = row_pitch * height;
            desc.usage = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
            desc.label = "staging";
            return device.create_buffer(desc);
        });

        tex.texture = execute([&] {
            auto desc            = GPUTextureDescriptor{};
            desc.size.width      = width;
            desc.size.height     = height;
            desc.size.depth      = 1;
            desc.array_layers    = 1;
            desc.dimension       = GPUTextureDimension::x2D;
            desc.format          = GPUTextureFormat::RGBA8UNORM;
            desc.mip_level_count = 1;
            desc.sample_count    = 1;
            desc.usage           = GPUTextureUsage::COPY_DST | GPUTextureUsage::TEXTURE_BINDING;
            desc.label           = "texture";
            return device.create_texture(desc);
        });

        tex.view = tex.texture.create_view();

        tex.buffer.map(GPUMapMode::WRITE);
        auto content = tex.buffer.get_mapped_range<uint>();
        for (uint y = 0; y < height; ++y) {
            for (uint x = 0; x < width; ++x) {
                content.at(y * texels_per_row + x) = color_rgba;
            }
        }
        tex.buffer.unmap();
        tex.upload();
        return tex;
    }

    void setup_textures()
    {
        // 4 solid colors: Red, Green, Blue, Yellow
        textures[0] = create_solid_texture(4, 4, 0xFF0000FF);
        textures[1] = create_solid_texture(4, 4, 0xFF00FF00);
        textures[2] = create_solid_texture(4, 4, 0xFFFF0000);
        textures[3] = create_solid_texture(4, 4, 0xFF00FFFF);
    }

    void setup_pipeline()
    {
        auto& device = RHI::get_current_device();

        auto module = execute([&]() {
            auto desc   = CompileDescriptor{};
            desc.module = "test_binding_arrays";
            desc.path   = "test_binding_arrays.slang";
            desc.source = binding_arrays_program;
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
            Array<GPUBindGroupEntry, 6> entries;

            // camera (binding 0, index 0)
            {
                auto& entry         = entries.at(0);
                entry.type          = GPUResourceType::BUFFER;
                entry.binding       = 0;
                entry.index         = 0;
                entry.buffer.buffer = uniform.ubuffer;
                entry.buffer.offset = 0;
                entry.buffer.size   = 0;
            }

            // sampler (binding 1, index 0)
            {
                auto& entry   = entries.at(1);
                entry.type    = GPUResourceType::SAMPLER;
                entry.binding = 1;
                entry.index   = 0;
                entry.sampler = sampler;
            }

            // textures array (binding 2, index 0..3)
            for (uint i = 0; i < 4; ++i) {
                auto& entry   = entries.at(2 + i);
                entry.type    = GPUResourceType::TEXTURE;
                entry.binding = 2;
                entry.index   = i;
                entry.texture = textures[i].view;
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
        command.set_bind_group(0, bind_group);
        command.draw_indexed(6, 1, 0, 0, 0);
        command.end_render_pass();
        postprocessing(command, backbuffer.texture);
        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::binding_arrays" * doctest::description("Rendering with sized binding arrays of textures."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    BindingArraysApp(desc).run();
}
#endif

#if defined(_WIN32)
TEST_CASE("rhi::d3d12::binding_arrays" * doctest::description("Rendering with sized binding arrays of textures."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    BindingArraysApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::binding_arrays" * doctest::description("Rendering with sized binding arrays of textures."))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    BindingArraysApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::binding_arrays" * doctest::description("Rendering with sized binding arrays of textures."))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    BindingArraysApp(desc).run();
}
