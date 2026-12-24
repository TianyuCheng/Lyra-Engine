#include <cmath>
#include <cstring>
#include "helper.h"

CString texture_cube_program = R"""(
struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

struct Params
{
    TextureCube<float4> cubemap;
    SamplerState        sampler;
};

ParameterBlock<Params> params;

[shader("vertex")]
VertexOutput vsmain(uint vertex_id : SV_VertexID)
{
    VertexOutput output;
    float2 pos = float2((vertex_id << 1) & 2, vertex_id & 2);
    output.uv       = pos;
    output.position = float4(pos * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target
{
    const float PI = 3.14159265359;
    float theta = (input.uv.x - 0.5) * 2.0 * PI;
    float phi   = (0.5 - input.uv.y) * PI;

    float3 dir = float3(
        cos(phi) * sin(theta),
        sin(phi),
        cos(phi) * cos(theta));

    return params.cubemap.Sample(params.sampler, normalize(dir));
}
)""";

struct TextureCubeApp : public TestApp
{
    GPUBuffer            staging;
    GPUTexture           texture;
    GPUTextureView       texview;
    GPUSampler           sampler;
    GPUBindGroup         bind_group;
    SimpleRenderPipeline pipeline;

    explicit TextureCubeApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        setup_sampler();
        setup_cubemap();
        setup_pipeline();
        setup_descriptors();
    }

    ~TextureCubeApp() override
    {
        auto& device = RHI::get_current_device();
        if (device.valid()) {
            device.wait();
            if (texview.valid()) texview.destroy();
            if (texture.valid()) texture.destroy();
            if (staging.valid()) staging.destroy();
            if (sampler.valid()) sampler.destroy();
        }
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
            desc.min_filter     = GPUFilterMode::LINEAR;
            desc.mag_filter     = GPUFilterMode::LINEAR;
            desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
            desc.max_anisotropy = 1;
            desc.label          = "cube_sampler";
            return device.create_sampler(desc);
        });
    }

    void setup_cubemap()
    {
        auto&          device     = RHI::get_current_device();
        constexpr uint FACE_SIZE  = 64;
        constexpr uint ROW_BYTES  = (FACE_SIZE * 4u + 255u) & ~255u;
        constexpr uint FACE_BYTES = ROW_BYTES * FACE_SIZE;

        auto tdesc            = GPUTextureDescriptor{};
        tdesc.label           = "test_cubemap";
        tdesc.size            = {FACE_SIZE, FACE_SIZE, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.array_layers    = 6;
        tdesc.format          = GPUTextureFormat::RGBA8UNORM;
        tdesc.usage           = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        tdesc.mip_level_count = 1;
        tdesc.sample_count    = 1;
        texture               = device.create_texture(tdesc);

        auto vdesc              = GPUTextureViewDescriptor{};
        vdesc.aspect            = GPUTextureAspect::COLOR;
        vdesc.dimension         = GPUTextureViewDimension::CUBE;
        vdesc.format            = GPUTextureFormat::RGBA8UNORM;
        vdesc.base_array_layer  = 0;
        vdesc.array_layer_count = 6;
        vdesc.base_mip_level    = 0;
        vdesc.mip_level_count   = 1;
        texview                 = texture.create_view(vdesc);

        auto sdesc               = GPUBufferDescriptor{};
        sdesc.label              = "cubemap_staging";
        sdesc.size               = FACE_BYTES * 6;
        sdesc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
        sdesc.mapped_at_creation = true;
        staging                  = device.create_buffer(sdesc);

        // Distinct color per face: +X Red, -X Cyan, +Y Green, -Y Magenta, +Z Blue, -Z Yellow
        const uint8_t face_colors[6][3] = {
            {230, 50, 50},  // +X
            {50, 220, 220}, // -X
            {50, 220, 70},  // +Y
            {220, 60, 220}, // -Y
            {60, 100, 235}, // +Z
            {235, 215, 50}, // -Z
        };

        auto mapped = staging.get_mapped_range<uint8_t>();
        for (uint face = 0; face < 6; ++face) {
            uint8_t* face_ptr = mapped.data + face * FACE_BYTES;
            for (uint y = 0; y < FACE_SIZE; ++y) {
                uint8_t* row_ptr = face_ptr + y * ROW_BYTES;
                for (uint x = 0; x < FACE_SIZE; ++x) {
                    bool    checker    = ((x / 8u) + (y / 8u)) % 2u == 0u;
                    float   scale      = checker ? 1.0f : 0.55f;
                    uint8_t r          = static_cast<uint8_t>(face_colors[face][0] * scale);
                    uint8_t g          = static_cast<uint8_t>(face_colors[face][1] * scale);
                    uint8_t b          = static_cast<uint8_t>(face_colors[face][2] * scale);
                    row_ptr[x * 4 + 0] = r;
                    row_ptr[x * 4 + 1] = g;
                    row_ptr[x * 4 + 2] = b;
                    row_ptr[x * 4 + 3] = 255;
                }
            }
        }
        staging.unmap();

        auto cmd = execute([&]() {
            auto cdesc  = GPUCommandBufferDescriptor{};
            cdesc.queue = GPUQueueType::DEFAULT;
            return device.create_command_buffer(cdesc);
        });

        cmd.resource_barrier(state_transition(texture, undefined_texture_state(), copy_dst_texture_state(), 0, tdesc.array_layers));
        for (uint face = 0; face < 6; ++face) {
            auto src           = GPUTexelCopyBufferInfo{};
            src.buffer         = staging;
            src.offset         = face * FACE_BYTES;
            src.bytes_per_row  = ROW_BYTES;
            src.rows_per_image = FACE_SIZE;

            auto dst      = GPUTexelCopyTextureInfo{};
            dst.texture   = texture;
            dst.mip_level = 0;
            dst.origin    = {0, 0, face};
            dst.aspect    = GPUTextureAspect::COLOR;

            cmd.copy_buffer_to_texture(src, dst, {FACE_SIZE, FACE_SIZE, 1});
        }
        cmd.resource_barrier(state_transition(texture, copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::PIXEL_SHADING), 0, tdesc.array_layers));
        cmd.submit();
        device.wait();
    }

    void setup_pipeline()
    {
        auto& device = RHI::get_current_device();

        auto module = execute([&]() {
            auto desc   = CompileDescriptor{};
            desc.module = "test_cube";
            desc.path   = "test_cube.slang";
            desc.source = texture_cube_program;
            return compiler->compile(desc);
        });

        auto reflection = compiler->reflect({
            {*module, "vsmain"},
            {*module, "fsmain"},
        });

        pipeline.vstride = 0;
        pipeline.init_color_state(get_backbuffer_format());
        pipeline.init_vshader(device, module->get(), "vsmain");
        pipeline.init_fshader(device, module->get(), "fsmain");
        pipeline.init_playout(device, reflection->get());
        pipeline.init_pipeline(device, reflection->get());
    }

    void setup_descriptors()
    {
        auto& device = RHI::get_current_device();

        bind_group = execute([&]() {
            Array<GPUBindGroupEntry, 2> entries;

            {
                auto& entry   = entries.at(0);
                entry.type    = GPUResourceType::TEXTURE;
                entry.binding = 0;
                entry.texture = texview;
            }

            {
                auto& entry   = entries.at(1);
                entry.type    = GPUResourceType::SAMPLER;
                entry.binding = 1;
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
        color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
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
        command.set_bind_group(0, bind_group);
        command.draw(3, 1, 0, 0);
        command.end_render_pass();
        postprocessing(command, backbuffer.texture);
        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::texture_cube" * doctest::description("Sampling a 6-face TextureCube equirectangularly."))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TextureCubeApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::texture_cube" * doctest::description("Sampling a 6-face TextureCube equirectangularly."))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TextureCubeApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::texture_cube" * doctest::description("Sampling a 6-face TextureCube equirectangularly."))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TextureCubeApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::texture_cube" * doctest::description("Sampling a 6-face TextureCube equirectangularly."))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    TextureCubeApp(desc).run();
}
