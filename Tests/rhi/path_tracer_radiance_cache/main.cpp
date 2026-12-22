#include "helper.h"
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/FrameScheduler.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/PathTracerTypes.h>

struct PathTracerRadianceCacheApp : public TestApp
{
    RendererPlugin plugin;
    RendererHandle renderer_handle;
    FrameScheduler scheduler;
    RenderView     view{};

    Vector<PathTracerVertex> cornell_vertices;
    Vector<uint>             cornell_indices;
    Vector<EmissiveTriangle> emissive_triangles;

    GPUBuffer cornell_vbuffer;
    GPUBuffer cornell_ibuffer;
    GPUBuffer cornell_ebuffer;
    GPUBuffer cornell_materials;
    GPUBlas   cornell_blas;
    GPUTlas   cornell_tlas;
    GPUBuffer cornell_scratch;
    usize     scratch_size = 0;

    void add_quad(
        const Vector3& p0,
        const Vector3& p1,
        const Vector3& p2,
        const Vector3& p3,
        const Vector3& normal,
        const Vector3& color,
        const Vector3& emission = Vector3(0.0f))
    {
        uint base = static_cast<uint>(cornell_vertices.size());
        cornell_vertices.push_back({p0, normal, color, emission});
        cornell_vertices.push_back({p1, normal, color, emission});
        cornell_vertices.push_back({p2, normal, color, emission});
        cornell_vertices.push_back({p3, normal, color, emission});

        cornell_indices.push_back(base + 0);
        cornell_indices.push_back(base + 1);
        cornell_indices.push_back(base + 2);
        cornell_indices.push_back(base + 0);
        cornell_indices.push_back(base + 2);
        cornell_indices.push_back(base + 3);

        if (glm::length(emission) > 0.0f) {
            float area1 = 0.5f * glm::length(glm::cross(p1 - p0, p2 - p0));
            float area2 = 0.5f * glm::length(glm::cross(p2 - p0, p3 - p0));
            emissive_triangles.push_back({p0, p1, p2, normal, emission, area1});
            emissive_triangles.push_back({p0, p2, p3, normal, emission, area2});
        }
    }

    void add_box(
        const Vector3& bmin,
        const Vector3& bmax,
        const Vector3& color,
        const Vector3& emission = Vector3(0.0f))
    {
        add_quad({bmin.x, bmax.y, bmin.z}, {bmin.x, bmax.y, bmax.z}, {bmax.x, bmax.y, bmax.z}, {bmax.x, bmax.y, bmin.z}, {0.0f, 1.0f, 0.0f}, color, emission);
        add_quad({bmin.x, bmin.y, bmax.z}, {bmin.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmax.z}, {0.0f, -1.0f, 0.0f}, color, emission);
        add_quad({bmax.x, bmin.y, bmin.z}, {bmax.x, bmax.y, bmin.z}, {bmax.x, bmax.y, bmax.z}, {bmax.x, bmin.y, bmax.z}, {1.0f, 0.0f, 0.0f}, color, emission);
        add_quad({bmin.x, bmin.y, bmax.z}, {bmin.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmin.z}, {bmin.x, bmin.y, bmin.z}, {-1.0f, 0.0f, 0.0f}, color, emission);
        add_quad({bmin.x, bmin.y, bmax.z}, {bmax.x, bmin.y, bmax.z}, {bmax.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmax.z}, {0.0f, 0.0f, 1.0f}, color, emission);
        add_quad({bmax.x, bmin.y, bmin.z}, {bmin.x, bmin.y, bmin.z}, {bmin.x, bmax.y, bmin.z}, {bmax.x, bmax.y, bmin.z}, {0.0f, 0.0f, -1.0f}, color, emission);
    }

    void build_cornell_geometry()
    {
        // Classic Cornell box with indirect bounce dominance
        add_quad({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 559.2f}, {552.8f, 0.0f, 559.2f}, {549.6f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.725f, 0.71f, 0.68f});
        add_quad({0.0f, 548.8f, 559.2f}, {0.0f, 548.8f, 0.0f}, {556.0f, 548.8f, 0.0f}, {556.0f, 548.8f, 559.2f}, {0.0f, -1.0f, 0.0f}, {0.725f, 0.71f, 0.68f});
        add_quad({0.0f, 0.0f, 559.2f}, {0.0f, 548.8f, 559.2f}, {556.0f, 548.8f, 559.2f}, {556.0f, 0.0f, 559.2f}, {0.0f, 0.0f, -1.0f}, {0.725f, 0.71f, 0.68f});
        add_quad({552.8f, 0.0f, 0.0f}, {556.0f, 0.0f, 559.2f}, {556.0f, 548.8f, 559.2f}, {556.0f, 548.8f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.14f, 0.45f, 0.091f});
        add_quad({0.0f, 0.0f, 559.2f}, {0.0f, 0.0f, 0.0f}, {0.0f, 548.8f, 0.0f}, {0.0f, 548.8f, 559.2f}, {1.0f, 0.0f, 0.0f}, {0.63f, 0.065f, 0.05f});

        // Ceiling area light
        add_quad({213.0f, 548.0f, 227.0f}, {213.0f, 548.0f, 332.0f}, {343.0f, 548.0f, 332.0f}, {343.0f, 548.0f, 227.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {17.0f, 12.0f, 4.0f});

        // Two interior boxes
        add_box({130.0f, 0.0f, 65.0f}, {290.0f, 165.0f, 225.0f}, {0.725f, 0.71f, 0.68f});
        add_box({265.0f, 0.0f, 295.0f}, {425.0f, 330.0f, 455.0f}, {0.725f, 0.71f, 0.68f});
    }

    void setup_buffers()
    {
        build_cornell_geometry();

        auto& current_device = RHI::get_current_device();

        GPUBufferDescriptor vdesc{};
        vdesc.label              = "pt_rc_vbuffer";
        vdesc.size               = sizeof(PathTracerVertex) * cornell_vertices.size();
        vdesc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        vdesc.mapped_at_creation = true;
        cornell_vbuffer          = current_device.create_buffer(vdesc);
        auto vmapped             = cornell_vbuffer.get_mapped_range<PathTracerVertex>();
        std::memcpy(vmapped.data, cornell_vertices.data(), vdesc.size);
        cornell_vbuffer.unmap();

        GPUBufferDescriptor idesc{};
        idesc.label              = "pt_rc_ibuffer";
        idesc.size               = sizeof(uint) * cornell_indices.size();
        idesc.usage              = GPUBufferUsage::INDEX | GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        idesc.mapped_at_creation = true;
        cornell_ibuffer          = current_device.create_buffer(idesc);
        auto imapped             = cornell_ibuffer.get_mapped_range<uint>();
        std::memcpy(imapped.data, cornell_indices.data(), idesc.size);
        cornell_ibuffer.unmap();

        GPUBufferDescriptor edesc{};
        edesc.label              = "pt_rc_ebuffer";
        edesc.size               = sizeof(EmissiveTriangle) * std::max<usize>(1, emissive_triangles.size());
        edesc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE;
        edesc.mapped_at_creation = true;
        cornell_ebuffer          = current_device.create_buffer(edesc);
        if (!emissive_triangles.empty()) {
            auto emapped = cornell_ebuffer.get_mapped_range<EmissiveTriangle>();
            std::memcpy(emapped.data, emissive_triangles.data(), sizeof(EmissiveTriangle) * emissive_triangles.size());
        }
        cornell_ebuffer.unmap();
        MaterialParams material{};
        cornell_materials = current_device.create_mapped_buffer("cornell_materials", GPUBufferUsage::STORAGE, &material, 1);

        view.render_extent        = {desc.width, desc.height};
        view.fov                  = 40.0f;
        view.near_plane           = 10.0f;
        view.far_plane            = 5000.0f;
        view.camera_position      = Vector3(278.0f, 273.0f, -800.0f);
        view.projection           = glm::perspective(glm::radians(view.fov), float(desc.width) / float(desc.height), view.near_plane, view.far_plane);
        view.view                 = glm::lookAt(view.camera_position, Vector3(278.0f, 273.0f, 0.0f), Vector3(0.0f, 1.0f, 0.0f));
        view.view_projection      = view.projection * view.view;
        view.inv_view             = glm::inverse(view.view);
        view.inv_projection       = glm::inverse(view.projection);
        view.inv_view_projection  = glm::inverse(view.view_projection);
        view.prev_view_projection = view.view_projection;
    }

    void setup_as()
    {
        auto& current_device = RHI::get_current_device();

        GPUBlasDescriptor bdesc{};
        bdesc.label = "pt_rc_blas";
        bdesc.flags = GPUBVHFlag::PREFER_FAST_TRACE;

        GPUBlasGeometrySizeDescriptor size{};
        size.type                    = GPUBlasType::TRIANGLE;
        size.triangles.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
        size.triangles.vertex_format = GPUVertexFormat::FLOAT32x3;
        size.triangles.vertex_count  = static_cast<uint>(cornell_vertices.size());
        size.triangles.index_count   = static_cast<uint>(cornell_indices.size());
        size.triangles.index_format  = GPUIndexFormat::UINT32;

        cornell_blas = current_device.create_blas(bdesc, {size});

        GPUTlasDescriptor tdesc{};
        tdesc.label         = "pt_rc_tlas";
        tdesc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
        tdesc.max_instances = 1;
        cornell_tlas        = current_device.create_tlas(tdesc);

        auto blas_sizes = current_device.get_blas_sizes(cornell_blas);
        auto tlas_sizes = current_device.get_tlas_sizes(cornell_tlas);
        scratch_size    = std::max(blas_sizes.build_size, tlas_sizes.build_size);

        GPUBufferDescriptor sdesc{};
        sdesc.label           = "pt_rc_scratch";
        sdesc.size            = scratch_size > 0 ? scratch_size : 65536;
        sdesc.usage           = GPUBufferUsage::STORAGE;
        sdesc.virtual_address = true;
        cornell_scratch       = current_device.create_buffer(sdesc);
    }

    void build_as()
    {
        auto& current_device = RHI::get_current_device();
        auto  cmd            = execute([&]() {
            GPUCommandBufferDescriptor cdesc{};
            cdesc.queue = GPUQueueType::DEFAULT;
            return current_device.create_command_buffer(cdesc);
        });

        GPUBlasTriangleGeometry tri{};
        tri.size.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
        tri.size.vertex_format = GPUVertexFormat::FLOAT32x3;
        tri.size.vertex_count  = static_cast<uint>(cornell_vertices.size());
        tri.size.index_count   = static_cast<uint>(cornell_indices.size());
        tri.size.index_format  = GPUIndexFormat::UINT32;
        tri.vertex_buffer      = cornell_vbuffer;
        tri.vertex_stride      = sizeof(PathTracerVertex);
        tri.first_vertex       = 0;
        tri.index_buffer       = cornell_ibuffer;
        tri.first_index        = 0;

        GPUBlasBuildEntry b_entry{};
        b_entry.blas                 = cornell_blas;
        b_entry.geometries.type      = GPUBlasType::TRIANGLE;
        b_entry.geometries.triangles = tri;
        cmd.build_blases(cornell_scratch, b_entry);

        GPUBufferBarrier barrier{};
        barrier.buffer     = cornell_scratch;
        barrier.size       = scratch_size;
        barrier.src_sync   = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.dst_sync   = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.src_access = GPUBarrierAccess::ACCELERATION_STRUCTURE_WRITE;
        barrier.dst_access = GPUBarrierAccess::ACCELERATION_STRUCTURE_READ;
        cmd.resource_barrier(barrier);

        GPUTlasInstance inst{};
        std::memset(inst.transform, 0, sizeof(inst.transform));
        inst.transform[0][0] = 1.0f;
        inst.transform[1][1] = 1.0f;
        inst.transform[2][2] = 1.0f;
        inst.mask            = 0xFF;
        inst.blas            = cornell_blas;

        Vector<GPUTlasInstance> insts;
        insts.push_back(inst);

        GPUTlasBuildEntry t_entry{};
        t_entry.tlas      = cornell_tlas;
        t_entry.instances = insts;
        cmd.build_tlases(cornell_scratch, t_entry);
        cmd.submit();
        current_device.wait();
    }

    void setup_renderer()
    {
        auto& current_device = RHI::get_current_device();

        REQUIRE(plugin.load("lyra-pathtracer"));
        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        RendererDescriptor rdesc{};
        rdesc.device          = current_device;
        rdesc.compiler        = *compiler;
        rdesc.initial_extent  = {desc.width, desc.height};
        rdesc.system_textures = &system_textures;
        rdesc.system_samplers = &system_samplers;
        rdesc.color_format    = get_backbuffer_format();
        rdesc.depth_format    = GPUTextureFormat::DEPTH32FLOAT;
        REQUIRE(api->create_renderer(renderer_handle, rdesc));
        REQUIRE(renderer_handle.valid());

        api->configure(
            renderer_handle,
            toml::parse(
                "max_bounces = 4\n"
                "samples_per_pixel = 2\n"
                "exposure = 0.45\n"
                "debug_mode = 0\n"
                "enable_radiance_cache = true\n"
                "radiance_cache_cell_size = 15.0\n"
                "radiance_cache_capacity = 262144\n"
                "radiance_cache_min_samples = 4\n"
                "radiance_cache_max_samples = 64\n"
                "radiance_cache_max_age = 120\n"
                "enable_denoiser = true\n"
                "denoiser_iterations = 4\n"));

        scheduler.init(current_device, 1);
    }

    explicit PathTracerRadianceCacheApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "Path tracer requires hardware compute / ray tracing";
            return;
        }
        if (skipped) return;
        setup_buffers();
        setup_as();
        build_as();
        setup_renderer();
    }

    ~PathTracerRadianceCacheApp() override
    {
        auto& current_device = RHI::get_current_device();
        if (current_device.valid()) {
            current_device.wait();
            if (renderer_handle.valid() && plugin.get_api()) {
                plugin.get_api()->delete_renderer(renderer_handle);
            }
            if (cornell_scratch.valid()) cornell_scratch.destroy();
            if (cornell_tlas.valid()) cornell_tlas.destroy();
            if (cornell_blas.valid()) cornell_blas.destroy();
            if (cornell_materials.valid()) cornell_materials.destroy();
            if (cornell_ebuffer.valid()) cornell_ebuffer.destroy();
            if (cornell_ibuffer.valid()) cornell_ibuffer.destroy();
            if (cornell_vbuffer.valid()) cornell_vbuffer.destroy();
            scheduler.shutdown();
        }
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        // Multiple sample graphs belong to one headless frame.
        scheduler.begin_frame();
        const uint accumulation_samples = 16;
        for (uint i = 0; i < accumulation_samples; ++i) {
            auto cmd = execute([&]() {
                GPUCommandBufferDescriptor cdesc{};
                cdesc.queue = GPUQueueType::DEFAULT;
                return device.create_command_buffer(cdesc);
            });

            FrameGraphBuilder builder;

            FrameGraphTexture backbuffer_tex{};
            backbuffer_tex.texture = backbuffer.texture;
            backbuffer_tex.view    = backbuffer.view;
            backbuffer_tex.format  = get_backbuffer_format();
            backbuffer_tex.state   = undefined_texture_state();
            auto color_target      = builder.import(backbuffer_tex);

            RenderScene scene{};
            scene.scene_tlas              = cornell_tlas;
            scene.scene_vbuffer           = BufferSlice{cornell_vbuffer, 0, sizeof(PathTracerVertex) * cornell_vertices.size()};
            scene.scene_ibuffer           = BufferSlice{cornell_ibuffer, 0, sizeof(uint) * cornell_indices.size()};
            scene.scene_materials         = BufferSlice{cornell_materials, 0, sizeof(MaterialParams)};
            scene.emissive_triangles      = BufferSlice{cornell_ebuffer, 0, sizeof(EmissiveTriangle) * emissive_triangles.size()};
            scene.emissive_triangle_count = static_cast<uint>(emissive_triangles.size());
            RenderFrameContext ctx{
                .builder        = builder,
                .view           = view,
                .scene          = scene,
                .view_uniforms  = nullptr,
                .scene_lighting = nullptr,
                .color_target   = color_target,
                .depth_target   = {},
                .color_format   = get_backbuffer_format(),
                .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
                .render_extent  = {desc.width, desc.height},
                .display_extent = {desc.width, desc.height},
            };

            auto outputs     = api->build_frame(renderer_handle, ctx);
            auto final_color = outputs.color;

            if (i == accumulation_samples - 1) {
                builder.add_pass(
                    "present_pass",
                    [&](FrameGraph::PassBuilder& pass) {
                        (void)pass.read(final_color, FrameGraphReadOp::NOP);
                        pass.preserve();
                    },
                    [this, final_color](FrameGraph::Resources& res, FrameGraphContext* fg_ctx) {
                        auto tex = res.get<FrameGraph::Texture>(final_color);
                        postprocessing(fg_ctx->cmdlist, tex->texture);
                    });
            }

            scheduler.execute(builder, cmd);
            cmd.submit();
            device.wait();
        }
        scheduler.end_frame();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::path_tracer_radiance_cache" * doctest::description("World-Space Radiance Cache Path Tracer Cornell Box"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAY_QUERY};
    PathTracerRadianceCacheApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::path_tracer_radiance_cache" * doctest::description("World-Space Radiance Cache Path Tracer Cornell Box"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAY_QUERY};
    PathTracerRadianceCacheApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::path_tracer_radiance_cache" * doctest::description("World-Space Radiance Cache Path Tracer Cornell Box"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAY_QUERY};
    PathTracerRadianceCacheApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::path_tracer_radiance_cache" * doctest::description("World-Space Radiance Cache Path Tracer Cornell Box"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    desc.features      = {GPUFeatureName::ACCELERATION_STRUCTURE, GPUFeatureName::RAY_QUERY};
    PathTracerRadianceCacheApp(desc).run();
}
