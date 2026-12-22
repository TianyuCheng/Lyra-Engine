#include "helper.h"
#include <Lyra/Scene/World.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/FrameScheduler.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/PathTracerTypes.h>

struct PathTracerApp : public TestApp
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

    void build_cornell_geometry()
    {
        // 0. Floor (White)
        add_quad({552.8f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 559.2f}, {549.6f, 0.0f, 559.2f}, {0.0f, 1.0f, 0.0f}, {0.73f, 0.73f, 0.73f});

        // 1. Ceiling (White)
        add_quad({556.0f, 548.8f, 0.0f}, {556.0f, 548.8f, 559.2f}, {0.0f, 548.8f, 559.2f}, {0.0f, 548.8f, 0.0f}, {0.0f, -1.0f, 0.0f}, {0.73f, 0.73f, 0.73f});

        // 2. Back wall (White)
        add_quad({549.6f, 0.0f, 559.2f}, {0.0f, 0.0f, 559.2f}, {0.0f, 548.8f, 559.2f}, {556.0f, 548.8f, 559.2f}, {0.0f, 0.0f, -1.0f}, {0.73f, 0.73f, 0.73f});

        // 3. Right wall (Green, x = 0)
        add_quad({0.0f, 0.0f, 559.2f}, {0.0f, 0.0f, 0.0f}, {0.0f, 548.8f, 0.0f}, {0.0f, 548.8f, 559.2f}, {1.0f, 0.0f, 0.0f}, {0.12f, 0.45f, 0.15f});

        // 4. Left wall (Red, x ~ 552)
        add_quad({552.8f, 0.0f, 0.0f}, {549.6f, 0.0f, 559.2f}, {556.0f, 548.8f, 559.2f}, {556.0f, 548.8f, 0.0f}, {-1.0f, 0.0f, 0.0f}, {0.65f, 0.05f, 0.05f});

        // Short block (5 faces, White)
        add_quad({130.0f, 165.0f, 65.0f}, {82.0f, 165.0f, 225.0f}, {240.0f, 165.0f, 272.0f}, {290.0f, 165.0f, 114.0f}, {0.0f, 1.0f, 0.0f}, {0.73f, 0.73f, 0.73f});
        add_quad({290.0f, 0.0f, 114.0f}, {290.0f, 165.0f, 114.0f}, {240.0f, 165.0f, 272.0f}, {240.0f, 0.0f, 272.0f}, {0.9534f, 0.0f, 0.3017f}, {0.73f, 0.73f, 0.73f});
        add_quad({130.0f, 0.0f, 65.0f}, {130.0f, 165.0f, 65.0f}, {290.0f, 165.0f, 114.0f}, {290.0f, 0.0f, 114.0f}, {0.2928f, 0.0f, -0.9562f}, {0.73f, 0.73f, 0.73f});
        add_quad({82.0f, 0.0f, 225.0f}, {82.0f, 165.0f, 225.0f}, {130.0f, 165.0f, 65.0f}, {130.0f, 0.0f, 65.0f}, {-0.9578f, 0.0f, -0.2873f}, {0.73f, 0.73f, 0.73f});
        add_quad({240.0f, 0.0f, 272.0f}, {240.0f, 165.0f, 272.0f}, {82.0f, 165.0f, 225.0f}, {82.0f, 0.0f, 225.0f}, {-0.2851f, 0.0f, 0.9585f}, {0.73f, 0.73f, 0.73f});

        // Tall block (5 faces, White)
        add_quad({423.0f, 330.0f, 247.0f}, {265.0f, 330.0f, 296.0f}, {314.0f, 330.0f, 456.0f}, {472.0f, 330.0f, 406.0f}, {0.0f, 1.0f, 0.0f}, {0.73f, 0.73f, 0.73f});
        add_quad({423.0f, 0.0f, 247.0f}, {423.0f, 330.0f, 247.0f}, {472.0f, 330.0f, 406.0f}, {472.0f, 0.0f, 406.0f}, {0.9556f, 0.0f, -0.2945f}, {0.73f, 0.73f, 0.73f});
        add_quad({472.0f, 0.0f, 406.0f}, {472.0f, 330.0f, 406.0f}, {314.0f, 330.0f, 456.0f}, {314.0f, 0.0f, 456.0f}, {0.3017f, 0.0f, 0.9534f}, {0.73f, 0.73f, 0.73f});
        add_quad({314.0f, 0.0f, 456.0f}, {314.0f, 330.0f, 456.0f}, {265.0f, 330.0f, 296.0f}, {265.0f, 0.0f, 296.0f}, {-0.9562f, 0.0f, 0.2928f}, {0.73f, 0.73f, 0.73f});
        add_quad({265.0f, 0.0f, 296.0f}, {265.0f, 330.0f, 296.0f}, {423.0f, 330.0f, 247.0f}, {423.0f, 0.0f, 247.0f}, {-0.2962f, 0.0f, -0.9551f}, {0.73f, 0.73f, 0.73f});

        // 15. Ceiling light quad (emissive white light source)
        add_quad({343.0f, 548.7f, 227.0f}, {343.0f, 548.7f, 332.0f}, {213.0f, 548.7f, 332.0f}, {213.0f, 548.7f, 227.0f}, {0.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 1.0f}, {18.0f, 18.0f, 18.0f});
    }

    void setup_buffers()
    {
        build_cornell_geometry();

        auto& current_device = RHI::get_current_device();

        // Vertex buffer
        GPUBufferDescriptor vdesc{};
        vdesc.label              = "cornell_vbuffer";
        vdesc.size               = sizeof(PathTracerVertex) * cornell_vertices.size();
        vdesc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        vdesc.mapped_at_creation = true;
        cornell_vbuffer          = current_device.create_buffer(vdesc);
        auto vmapped             = cornell_vbuffer.get_mapped_range<PathTracerVertex>();
        std::memcpy(vmapped.data, cornell_vertices.data(), vdesc.size);
        cornell_vbuffer.unmap();

        // Index buffer
        GPUBufferDescriptor idesc{};
        idesc.label              = "cornell_ibuffer";
        idesc.size               = sizeof(uint) * cornell_indices.size();
        idesc.usage              = GPUBufferUsage::INDEX | GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        idesc.mapped_at_creation = true;
        cornell_ibuffer          = current_device.create_buffer(idesc);
        auto imapped             = cornell_ibuffer.get_mapped_range<uint>();
        std::memcpy(imapped.data, cornell_indices.data(), idesc.size);
        cornell_ibuffer.unmap();

        // Emissive triangles buffer
        GPUBufferDescriptor edesc{};
        edesc.label              = "cornell_ebuffer";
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

        // Camera view setup
        view.render_extent        = {desc.width, desc.height};
        view.fov                  = 39.3077f;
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

        // BLAS
        GPUBlasDescriptor bdesc{};
        bdesc.label = "cornell_blas";
        bdesc.flags = GPUBVHFlag::PREFER_FAST_TRACE;

        GPUBlasGeometrySizeDescriptor size{};
        size.type                    = GPUBlasType::TRIANGLE;
        size.triangles.flags         = GPUBVHGeometryFlag::BVH_OPAQUE;
        size.triangles.vertex_format = GPUVertexFormat::FLOAT32x3;
        size.triangles.vertex_count  = static_cast<uint>(cornell_vertices.size());
        size.triangles.index_count   = static_cast<uint>(cornell_indices.size());
        size.triangles.index_format  = GPUIndexFormat::UINT32;

        cornell_blas = current_device.create_blas(bdesc, {size});

        // TLAS
        GPUTlasDescriptor tdesc{};
        tdesc.label         = "cornell_tlas";
        tdesc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
        tdesc.max_instances = 1;
        cornell_tlas        = current_device.create_tlas(tdesc);

        auto blas_sizes = current_device.get_blas_sizes(cornell_blas);
        auto tlas_sizes = current_device.get_tlas_sizes(cornell_tlas);
        scratch_size    = std::max(blas_sizes.build_size, tlas_sizes.build_size);

        GPUBufferDescriptor sdesc{};
        sdesc.label           = "cornell_scratch";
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

        // Build BLAS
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

        // Barrier for BLAS completion
        GPUBufferBarrier barrier{};
        barrier.buffer     = cornell_scratch;
        barrier.size       = scratch_size;
        barrier.src_sync   = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.dst_sync   = GPUBarrierSync::ACCELERATION_STRUCTURE_BUILD;
        barrier.src_access = GPUBarrierAccess::ACCELERATION_STRUCTURE_WRITE;
        barrier.dst_access = GPUBarrierAccess::ACCELERATION_STRUCTURE_READ;
        cmd.resource_barrier(barrier);

        // Build TLAS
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

        api->configure(renderer_handle, toml::parse("max_bounces = 4\nsamples_per_pixel = 1\nexposure = 0.95\ndebug_mode = 0\nenable_denoiser = true\ndenoiser_iterations = 4\n"));

        scheduler.init(current_device, 1);
    }

    enum struct Fixture
    {
        Cornell,
        Extracted
    };
    Fixture fixture;
    explicit PathTracerApp(const TestAppDescriptor& desc, Fixture mode = Fixture::Cornell) : TestApp(desc), fixture(mode)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "Path tracer requires hardware compute / ray tracing";
            return;
        }
        if (skipped) return;
        if (fixture == Fixture::Cornell) {
            setup_buffers();
            setup_as();
            build_as();
        }
        setup_renderer();
    }

    ~PathTracerApp() override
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
        if (fixture == Fixture::Extracted) {
            render_extracted(backbuffer);
            return;
        }
        RenderScene scene{};
        scene.scene_materials         = BufferSlice{cornell_materials, 0, sizeof(MaterialParams)};
        scene.scene_tlas              = cornell_tlas;
        scene.scene_vbuffer           = BufferSlice{cornell_vbuffer, 0, sizeof(PathTracerVertex) * cornell_vertices.size()};
        scene.scene_ibuffer           = BufferSlice{cornell_ibuffer, 0, sizeof(uint) * cornell_indices.size()};
        scene.emissive_triangles      = BufferSlice{cornell_ebuffer, 0, sizeof(EmissiveTriangle) * emissive_triangles.size()};
        scene.emissive_triangle_count = static_cast<uint>(emissive_triangles.size());
        render_scene(backbuffer, scene, 16);
    }

    void render_extracted(const GPUSurfaceTexture& backbuffer)
    {
        auto api = plugin.get_api();
        REQUIRE(api->configure(renderer_handle, toml::parse("debug_mode = 2\nenable_denoiser = false\nmax_bounces = 1\n")));
        view.render_extent        = {desc.width, desc.height};
        view.camera_position      = Vector3(0, 0, 3);
        view.view                 = glm::lookAt(view.camera_position, Vector3(0), Vector3(0, 1, 0));
        view.projection           = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
        view.view_projection      = view.projection * view.view;
        view.prev_view_projection = view.view_projection;
        view.inv_projection       = glm::inverse(view.projection);
        view.inv_view             = glm::inverse(view.view);
        view.inv_view_projection  = glm::inverse(view.view_projection);

        GeometryCache geometry(resource_retire, 65536);
        RenderWorld   rw(geometry);
        World         world;
        auto          cube   = world.create();
        auto          sphere = world.create();
        world.registry.emplace<Mesh>(cube, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_CUBE_GUID), .material = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID)});
        world.registry.emplace<Mesh>(sphere, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_SPHERE_GUID), .material = MaterialAssetHandle(PROCEDURAL_MATERIAL_SPHERE_GUID)});
        world.registry.get<TransformWorld>(sphere).xform = glm::translate(Matrix4x4(1), Vector3(1.5f, 0, 0));

        // With a fixed 90-degree camera, the object centers project to
        // quarter-width intervals. Probe well inside each silhouette.
        for (uint frame = 0; frame < 2; ++frame) {
            world.registry.patch<TransformWorld>(cube, [&](TransformWorld& t) {
                t.xform = glm::translate(Matrix4x4(1), Vector3(frame ? 0.0f : -1.5f, 0, 0));
            });
            rw.extract(world, api->get_capabilities());
            REQUIRE(rw.get_scene().has_ray_tracing_scene());
            REQUIRE_EQ(rw.get_scene().bvh_instances.size(), 2u);
            render_scene(backbuffer, rw.get_scene(), 1);
            render_target.buffer.map(GPUMapMode::READ);
            auto pixels = render_target.buffer.get_mapped_range<uint8_t>();
            REQUIRE(pixels.data != nullptr);
            auto red = [&](uint quarter) {
                return pixels.data[4 * ((desc.height / 2) * desc.width + quarter * desc.width / 4)];
            };
            CHECK_GT(red(frame ? 2 : 1), 64);
            CHECK_LT(red(frame ? 1 : 2), 16);
            CHECK_GT(red(3), 64);
            render_target.buffer.unmap();
        }
    }

    void render_scene(const GPUSurfaceTexture& backbuffer, const RenderScene& scene, uint accumulation_samples)
    {
        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        // Multiple sample graphs belong to one headless frame.
        scheduler.begin_frame();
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
TEST_CASE("rhi::vulkan::path_tracer" * doctest::description("Reference Path Tracer Cornell Box"))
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
    PathTracerApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::path_tracer" * doctest::description("Reference Path Tracer Cornell Box"))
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
    PathTracerApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::path_tracer" * doctest::description("Reference Path Tracer Cornell Box"))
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
    PathTracerApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::path_tracer" * doctest::description("Reference Path Tracer Cornell Box"))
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
    PathTracerApp(desc).run();
}

#if defined(__APPLE__) || defined(WIN32) || defined(LYRA_VULKAN_SUPPORT)
TEST_CASE("rhi::path_tracer_extracted_meshes")
{
    TestAppDescriptor desc{};
    desc.name = "extracted_meshes";
#ifdef __APPLE__
    desc.backend = RHIBackend::METAL;
#elif defined(WIN32)
    desc.backend = RHIBackend::D3D12;
#else
    desc.backend = RHIBackend::VULKAN;
#endif
    desc.width = desc.height = 128;
    desc.features            = path_tracer_requirements().required_gpu_features;
    PathTracerApp(desc, PathTracerApp::Fixture::Extracted).run();
}
#endif
