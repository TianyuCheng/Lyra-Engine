

#include <Lyra/Graphics/RHIAPI.h>

#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/RenderView.h>
#include <Lyra/Rendering/RenderScene.h>
#include <Lyra/Rendering/Passes/GaussianSplatPass.h>

#include "helper.h"

using namespace lyra;

static Vector4 sh0_from_rgb(const Vector3& rgb)
{
    constexpr float INV_SH_C0 = 1.0f / 0.28209479177387814f;
    const Vector3   dc        = (rgb - Vector3(0.5f)) * INV_SH_C0;
    return Vector4(dc, 0.0f);
}

static Vector4 make_quat(const Vector3& axis, float angle_rad)
{
    const Vector3 n = glm::normalize(axis);
    const float   s = std::sin(angle_rad * 0.5f);
    const float   c = std::cos(angle_rad * 0.5f);
    return Vector4(n.x * s, n.y * s, n.z * s, c);
}

struct GaussianSplatApp : public TestApp
{
    GaussianSplatPass     splat_pass;
    FrameGraph::Allocator fg_allocator{&resource_retire};
    FrameArena            arena;
    GPUBuffer             splat_buffer;
    uint                  splat_count = 0;

    explicit GaussianSplatApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (skipped) {
            return;
        }

        auto& device = RHI::get_current_device();
        REQUIRE(splat_pass.init(make_init_context(), {.color_format = get_backbuffer_format(), .depth_format = std::nullopt}));

        // Build a deterministic procedural 3DGS cloud:
        // - 36 spiraled anisotropic ellipsoids with varying depths, rotations, and opacities
        // - 3 large overlapping foreground/midground translucent ellipsoids to test depth sort & alpha blend
        Vector<GPUGaussianSplat> splats;

        for (int i = 0; i < 36; ++i) {
            const float t     = static_cast<float>(i) / 35.0f;
            const float angle = t * 6.2831853f * 2.0f;
            const float r     = 0.45f + 1.35f * t;
            const float x     = r * std::cos(angle);
            const float y     = (t - 0.5f) * 1.4f;
            const float z     = r * std::sin(angle);

            const Vector3 scale(0.22f + 0.12f * std::sin(t * 9.0f), 0.11f, 0.16f);
            const Vector4 rot = make_quat(Vector3(0.3f, 1.0f, 0.2f), angle * 0.7f);
            const Vector3 col(
                0.5f + 0.45f * std::cos(angle),
                0.5f + 0.45f * std::cos(angle + 2.094f),
                0.5f + 0.45f * std::cos(angle + 4.188f));

            GPUGaussianSplat s{};
            s.position_radius = Vector4(x, y, z, 3.0f * scale.x);
            s.scale_opacity   = Vector4(scale, 0.72f);
            s.rotation        = rot;
            s.sh0_flags       = sh0_from_rgb(col);
            splats.push_back(s);
        }

        // Overlapping central ellipsoids at distinct depths to verify back-to-front sorting
        {
            GPUGaussianSplat back{};
            back.position_radius = Vector4(-0.25f, 0.0f, -0.6f, 1.5f);
            back.scale_opacity   = Vector4(0.45f, 0.22f, 0.22f, 0.85f);
            back.rotation        = make_quat(Vector3(0.0f, 0.0f, 1.0f), 0.45f);
            back.sh0_flags       = sh0_from_rgb(Vector3(0.15f, 0.55f, 0.95f));
            splats.push_back(back);

            GPUGaussianSplat mid{};
            mid.position_radius = Vector4(0.0f, 0.05f, 0.0f, 1.5f);
            mid.scale_opacity   = Vector4(0.38f, 0.18f, 0.20f, 0.70f);
            mid.rotation        = make_quat(Vector3(0.0f, 0.0f, 1.0f), -0.55f);
            mid.sh0_flags       = sh0_from_rgb(Vector3(0.95f, 0.30f, 0.25f));
            splats.push_back(mid);

            GPUGaussianSplat front{};
            front.position_radius = Vector4(0.25f, -0.05f, 0.6f, 1.5f);
            front.scale_opacity   = Vector4(0.32f, 0.15f, 0.18f, 0.65f);
            front.rotation        = make_quat(Vector3(0.2f, 0.8f, 0.4f), 0.85f);
            front.sh0_flags       = sh0_from_rgb(Vector3(0.25f, 0.92f, 0.45f));
            splats.push_back(front);
        }

        splat_count = static_cast<uint>(splats.size());

        GPUBufferDescriptor bdesc{};
        bdesc.label              = "test_gsplat_buffer";
        bdesc.size               = static_cast<GPUSize64>(splats.size()) * sizeof(GPUGaussianSplat);
        bdesc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_WRITE;
        bdesc.mapped_at_creation = true;
        splat_buffer             = device.create_buffer(bdesc);
        auto mapped              = splat_buffer.get_mapped_range();
        if (mapped.data) {
            std::memcpy(mapped.data, splats.data(), static_cast<usize>(bdesc.size));
        }
        splat_buffer.unmap();
    }

    ~GaussianSplatApp() override
    {
        if (skipped) {
            return;
        }

        auto& device = RHI::get_current_device();
        device.wait();
        if (splat_buffer.valid()) {
            splat_buffer.destroy();
        }
        splat_pass.destroy();
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        if (skipped) {
            return;
        }

        auto& device  = RHI::get_current_device();
        auto  command = device.create_command_buffer({});

        if (desc.window) {
            command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
            command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
        }

        FrameGraphBuilder builder;

        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        RenderView view{};
        view.camera_position = Vector3(0.0f, 1.1f, 4.4f);
        view.view            = glm::lookAt(view.camera_position, Vector3(0.0f, 0.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f));
        view.projection      = glm::perspective(glm::radians(48.0f), float(desc.width) / float(desc.height), 0.1f, 100.0f);
        view.inv_view        = glm::inverse(view.view);
        view.inv_projection  = glm::inverse(view.projection);
        view.render_extent   = {desc.width, desc.height};
        view.near_plane      = 0.1f;

        RenderScene            scene{};
        GaussianSplatPrimitive prim{};
        prim.geometry.splats.buffer = splat_buffer.handle;
        prim.geometry.splats.size   = static_cast<GPUSize64>(splat_count) * sizeof(GPUGaussianSplat);
        prim.geometry.splat_count   = splat_count;
        prim.geometry.sh_degree     = 0;
        scene.gaussian_splats.push_back(prim);

        GaussianSplatPassParams gs_params{};
        gs_params.color_target  = color_target;
        gs_params.view          = view;
        gs_params.scene         = scene;
        gs_params.color_load_op = GPULoadOp::CLEAR;

        auto gs_data = splat_pass.add(builder, gs_params);

        builder.add_pass(
            "present_pass",
            [&](FrameGraphPassBuilder& pass) {
                (void)pass.read(gs_data.color_output, FrameGraphReadOp::NOP);
                pass.preserve();
            },
            [this, out_h = gs_data.color_output](FrameGraphResources& res, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) {
                    return;
                }
                auto tex = res.get<FrameGraphTexture>(out_h);
                if (tex) {
                    postprocessing(ctx->cmdlist, tex->texture);
                }
            });

        auto graph      = builder.build();
        auto fg_context = FrameGraphContext{device, swp, command, &arena};
        graph->execute(&fg_context, &fg_allocator);
        command.submit();
    }
};

#ifdef __APPLE__
TEST_CASE("rhi::metal::gaussian_splat" * doctest::description("Render procedural 3DGS cloud on Metal"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    GaussianSplatApp(desc).run();
}
#endif

TEST_CASE("rhi::vulkan::gaussian_splat" * doctest::description("Render procedural 3DGS cloud on Vulkan"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    GaussianSplatApp(desc).run();
}

TEST_CASE("rhi::softgpu::gaussian_splat" * doctest::description("Render procedural 3DGS cloud on SoftGPU"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    GaussianSplatApp(desc).run();
}
