#include "helper.h"
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/Passes/VignettePass.h>

/**
 * @file main.cpp
 * @brief RHI validation test for optical vignette post-processing (VignettePass).
 *
 * Verifies smooth radial edge darkening and aspect-corrected circular falloff
 * over a bright gradient and checkerboard test scene.
 */

using namespace lyra;

namespace
{
    CString vignette_scene_program = R"""(
struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VertexOutput vsmain(uint vertex_id : SV_VertexID)
{
    static const float2 quad_vertices[6] = {
        float2(-1.0, -1.0),
        float2( 1.0, -1.0),
        float2( 1.0,  1.0),
        float2(-1.0, -1.0),
        float2( 1.0,  1.0),
        float2(-1.0,  1.0),
    };

    float2 p = quad_vertices[vertex_id];
    VertexOutput output;
    output.position = float4(p, 0.0, 1.0);
    output.uv       = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return output;
}

[shader("fragment")]
float4 fsmain(VertexOutput input) : SV_Target
{
    float2 uv = input.uv;

    // Bright pastel gradient with subtle checkerboard grid to make radial falloff obvious
    float3 base_color = lerp(float3(0.95, 0.75, 0.45), float3(0.45, 0.80, 0.98), uv.x);
    base_color        = lerp(base_color, float3(0.92, 0.92, 0.95), 0.35 * (1.0 - uv.y));

    float2 cell    = floor(uv * float2(16.0, 12.0));
    float  checker = fmod(cell.x + cell.y, 2.0);
    base_color *= lerp(0.82, 1.0, checker);

    return float4(base_color, 1.0);
}
)""";

    struct ScenePassData
    {
        FrameGraphHandle<FrameGraphTexture> color;
    };
} // namespace

struct PostprocessVignetteApp : public TestApp
{
    VignettePass         vignette_pass;
    SimpleRenderPipeline scene_pipeline;
    FrameGraphAllocator  allocator{&resource_retire};
    FrameArena           arena;

    explicit PostprocessVignetteApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();

        // 1. Setup scene generator pipeline
        auto module = execute([&]() {
            auto sdesc   = CompileDescriptor{};
            sdesc.module = "vignette_scene_generator";
            sdesc.path   = "vignette_scene_generator.slang";
            sdesc.source = vignette_scene_program;
            return compiler->compile(sdesc);
        });
        REQUIRE(module != nullptr);

        auto reflection = compiler->reflect({
            {*module, "vsmain"},
            {*module, "fsmain"},
        });
        REQUIRE(reflection != nullptr);

        scene_pipeline.init_color_state(GPUTextureFormat::RGBA8UNORM);
        scene_pipeline.init_vshader(device, module->get(), "vsmain");
        scene_pipeline.init_fshader(device, module->get(), "fsmain");
        scene_pipeline.init_playout(device, reflection->get());
        scene_pipeline.init_pipeline(device, reflection->get());
        REQUIRE(scene_pipeline.pipeline.valid());

        // 2. Initialize Vignette pass
        auto              sys_res = get_system_resources();
        RenderInitContext init_ctx{.device = device, .compiler = *compiler, .system_resources = &sys_res};
        REQUIRE(vignette_pass.init(init_ctx, {.output_format = get_backbuffer_format()}));
    }

    ~PostprocessVignetteApp() override
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();
        device.wait();

        if (scene_pipeline.pipeline.valid()) scene_pipeline.pipeline.destroy();
        if (scene_pipeline.playout.valid()) scene_pipeline.playout.destroy();
        if (scene_pipeline.vshader.valid()) scene_pipeline.vshader.destroy();
        if (scene_pipeline.fshader.valid()) scene_pipeline.fshader.destroy();

        vignette_pass.destroy();
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();

        auto command = execute([&]() {
            auto cmd_desc  = GPUCommandBufferDescriptor{};
            cmd_desc.queue = GPUQueueType::DEFAULT;
            return device.create_command_buffer(cmd_desc);
        });

        if (desc.window) {
            command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
            command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
        }

        FrameGraphBuilder builder;
        GPUExtent2D       extent{desc.width, desc.height};

        // 1. Generate bright gradient + checkerboard test scene
        auto scene_data = builder.add_pass<ScenePassData>(
            "generate_vignette_scene",
            [&](ScenePassData& data, FrameGraphPassBuilder& pass_builder) {
                auto cdesc            = GPUTextureDescriptor{};
                cdesc.label           = "vignette_scene_color";
                cdesc.size.width      = extent.width;
                cdesc.size.height     = extent.height;
                cdesc.size.depth      = 1;
                cdesc.dimension       = GPUTextureDimension::x2D;
                cdesc.format          = GPUTextureFormat::RGBA8UNORM;
                cdesc.usage           = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                cdesc.mip_level_count = 1;
                data.color            = pass_builder.create<FrameGraphTexture>(cdesc);
                data.color            = pass_builder.render(data.color);
            },
            [this, extent](const ScenePassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) return;

                auto color_tex = resources.get<FrameGraphTexture>(data.color);
                if (!color_tex) return;

                auto color_att        = GPURenderPassColorAttachment{};
                color_att.view        = color_tex->view;
                color_att.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
                color_att.load_op     = GPULoadOp::CLEAR;
                color_att.store_op    = GPUStoreOp::STORE;

                auto pass_desc              = GPURenderPassDescriptor{};
                pass_desc.color_attachments = color_att;

                auto cmd = ctx->cmdlist;
                cmd.begin_render_pass(pass_desc);
                cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
                cmd.set_scissor_rect(0, 0, extent.width, extent.height);
                cmd.set_pipeline(scene_pipeline.pipeline);
                cmd.draw(6, 1, 0, 0);
                cmd.end_render_pass();
            });

        // 2. Vignette pass writing into backbuffer
        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        VignetteSettings vignette_settings{
            .center     = {0.5f, 0.5f},
            .color      = {0.0f, 0.0f, 0.0f},
            .intensity  = 0.75f,
            .radius     = 0.75f,
            .smoothness = 0.65f,
            .roundness  = 1.0f,
            .enabled    = true,
        };

        auto vignette_res = vignette_pass.add(
            builder,
            scene_data.color,
            extent,
            get_backbuffer_format(),
            vignette_settings,
            color_target);

        // 3. Present
        builder.add_pass(
            "present_pass",
            [&](FrameGraphPassBuilder& pass) {
                (void)pass.read(vignette_res.color_output, FrameGraphReadOp::NOP);
                pass.preserve();
            },
            [this, out_h = vignette_res.color_output](FrameGraphResources& res, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) return;
                auto tex = res.get<FrameGraphTexture>(out_h);
                if (tex) {
                    postprocessing(ctx->cmdlist, tex->texture);
                }
            });

        auto graph      = builder.build();
        auto fg_context = FrameGraphContext{device, swp, command, &arena};
        graph->execute(&fg_context, &allocator);

        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::postprocess_vignette" * doctest::description("Optical vignette post-processing"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PostprocessVignetteApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::postprocess_vignette" * doctest::description("Optical vignette post-processing"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PostprocessVignetteApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::postprocess_vignette" * doctest::description("Optical vignette post-processing"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    PostprocessVignetteApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::postprocess_vignette" * doctest::description("Optical vignette post-processing"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    PostprocessVignetteApp(desc).run();
}
