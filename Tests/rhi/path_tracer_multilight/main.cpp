#include "helper.h"
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/FrameScheduler.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/PathTracerTypes.h>

struct PathTracerMultiLightApp : public TestApp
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
        // +Y (top)
        add_quad({bmin.x, bmax.y, bmin.z}, {bmin.x, bmax.y, bmax.z}, {bmax.x, bmax.y, bmax.z}, {bmax.x, bmax.y, bmin.z}, {0.0f, 1.0f, 0.0f}, color, emission);
        // -Y (bottom)
        add_quad({bmin.x, bmin.y, bmax.z}, {bmin.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmin.z}, {bmax.x, bmin.y, bmax.z}, {0.0f, -1.0f, 0.0f}, color, emission);
        // +X (right)
        add_quad({bmax.x, bmin.y, bmin.z}, {bmax.x, bmax.y, bmin.z}, {bmax.x, bmax.y, bmax.z}, {bmax.x, bmin.y, bmax.z}, {1.0f, 0.0f, 0.0f}, color, emission);
        // -X (left)
        add_quad({bmin.x, bmin.y, bmax.z}, {bmin.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmin.z}, {bmin.x, bmin.y, bmin.z}, {-1.0f, 0.0f, 0.0f}, color, emission);
        // +Z (back)
        add_quad({bmin.x, bmin.y, bmax.z}, {bmax.x, bmin.y, bmax.z}, {bmax.x, bmax.y, bmax.z}, {bmin.x, bmax.y, bmax.z}, {0.0f, 0.0f, 1.0f}, color, emission);
        // -Z (front)
        add_quad({bmax.x, bmin.y, bmin.z}, {bmin.x, bmin.y, bmin.z}, {bmin.x, bmax.y, bmin.z}, {bmax.x, bmax.y, bmin.z}, {0.0f, 0.0f, -1.0f}, color, emission);
    }

    void build_multilight_cornell_geometry()
    {
        const float rx0 = -360.0f, rx1 = 360.0f;
        const float ry0 = 0.0f, ry1 = 320.0f;
        const float rz0 = -220.0f, rz1 = 900.0f;

        // Floor & Ceiling
        add_quad({rx0, ry0, rz0}, {rx0, ry0, rz1}, {rx1, ry0, rz1}, {rx1, ry0, rz0}, {0.0f, 1.0f, 0.0f}, {0.72f, 0.72f, 0.72f});
        add_quad({rx0, ry1, rz1}, {rx0, ry1, rz0}, {rx1, ry1, rz0}, {rx1, ry1, rz1}, {0.0f, -1.0f, 0.0f}, {0.72f, 0.72f, 0.72f});

        // Back wall & Front wall (behind camera)
        add_quad({rx0, ry0, rz1}, {rx0, ry1, rz1}, {rx1, ry1, rz1}, {rx1, ry0, rz1}, {0.0f, 0.0f, -1.0f}, {0.72f, 0.72f, 0.72f});
        add_quad({rx1, ry0, rz0}, {rx1, ry1, rz0}, {rx0, ry1, rz0}, {rx0, ry0, rz0}, {0.0f, 0.0f, 1.0f}, {0.55f, 0.55f, 0.55f});

        // Left wall (warm terracotta) & Right wall (cool slate-teal)
        add_quad({rx0, ry0, rz1}, {rx0, ry0, rz0}, {rx0, ry1, rz0}, {rx0, ry1, rz1}, {1.0f, 0.0f, 0.0f}, {0.65f, 0.22f, 0.18f});
        add_quad({rx1, ry0, rz0}, {rx1, ry0, rz1}, {rx1, ry1, rz1}, {rx1, ry1, rz0}, {-1.0f, 0.0f, 0.0f}, {0.18f, 0.45f, 0.48f});

        // 3x3 grid of tall pillars creating rich overlapping occlusion
        const float px_coords[3] = {-180.0f, 0.0f, 180.0f};
        const float pz_coords[3] = {120.0f, 380.0f, 640.0f};
        const float p_half       = 26.0f;

        for (int iz = 0; iz < 3; ++iz) {
            for (int ix = 0; ix < 3; ++ix) {
                float px = px_coords[ix];
                float pz = pz_coords[iz];
                add_box({px - p_half, ry0, pz - p_half}, {px + p_half, ry1, pz + p_half}, {0.70f, 0.70f, 0.72f});

                // Pillar-mounted sconces on alternating faces (many occluded from camera / other bays)
                Vector3 sconce_emit = ((ix + iz) % 2 == 0) ? Vector3(16.0f, 9.0f, 4.0f) : Vector3(4.0f, 10.0f, 18.0f);
                add_box({px + p_half + 0.5f, 150.0f, pz - 8.0f}, {px + p_half + 4.0f, 175.0f, pz + 8.0f}, {1.0f, 1.0f, 1.0f}, sconce_emit);
                add_box({px - p_half - 4.0f, 150.0f, pz - 8.0f}, {px - p_half - 0.5f, 175.0f, pz + 8.0f}, {1.0f, 1.0f, 1.0f}, sconce_emit * 0.6f);
                add_box({px - 8.0f, 195.0f, pz + p_half + 0.5f}, {px + 8.0f, 215.0f, pz + p_half + 4.0f}, {1.0f, 1.0f, 1.0f}, Vector3(14.0f, 12.0f, 10.0f));
            }
        }

        // Low crates / plinths for floor-level occlusion
        add_box({-120.0f, 0.0f, 210.0f}, {-50.0f, 68.0f, 280.0f}, {0.68f, 0.66f, 0.62f});
        add_box({55.0f, 0.0f, 470.0f}, {130.0f, 85.0f, 545.0f}, {0.62f, 0.66f, 0.68f});
        add_box({-290.0f, 0.0f, 490.0f}, {-230.0f, 55.0f, 560.0f}, {0.68f, 0.68f, 0.68f});

        // Hanging ceiling light boxes across bays (4x6 grid, varying intensities for high importance contrast)
        for (int gz = 0; gz < 6; ++gz) {
            for (int gx = 0; gx < 4; ++gx) {
                float   cx    = -270.0f + float(gx) * 180.0f;
                float   cz    = -20.0f + float(gz) * 165.0f;
                bool    hero  = ((gx + gz * 2) % 5 == 0);
                float   power = hero ? 28.0f : 4.5f;
                Vector3 emit  = ((gx + gz) % 2 == 0)
                                    ? Vector3(1.0f, 0.88f, 0.72f) * power
                                    : Vector3(0.72f, 0.86f, 1.0f) * power;
                add_box({cx - 10.0f, 275.0f, cz - 10.0f}, {cx + 10.0f, 288.0f, cz + 10.0f}, {1.0f, 1.0f, 1.0f}, emit);
            }
        }

        // Floor-level accent light strips along side walls
        for (int i = 0; i < 6; ++i) {
            float cz = 40.0f + float(i) * 140.0f;
            add_box({rx0 + 2.0f, 10.0f, cz - 12.0f}, {rx0 + 8.0f, 22.0f, cz + 12.0f}, {1.0f, 1.0f, 1.0f}, Vector3(18.0f, 6.0f, 4.0f));
            add_box({rx1 - 8.0f, 10.0f, cz - 12.0f}, {rx1 - 2.0f, 22.0f, cz + 12.0f}, {1.0f, 1.0f, 1.0f}, Vector3(4.0f, 14.0f, 18.0f));
        }
    }

    void setup_buffers()
    {
        build_multilight_cornell_geometry();

        auto& current_device = RHI::get_current_device();

        GPUBufferDescriptor vdesc{};
        vdesc.label              = "pt_ml_vbuffer";
        vdesc.size               = sizeof(PathTracerVertex) * cornell_vertices.size();
        vdesc.usage              = GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        vdesc.mapped_at_creation = true;
        cornell_vbuffer          = current_device.create_buffer(vdesc);
        auto vmapped             = cornell_vbuffer.get_mapped_range<PathTracerVertex>();
        std::memcpy(vmapped.data, cornell_vertices.data(), vdesc.size);
        cornell_vbuffer.unmap();

        GPUBufferDescriptor idesc{};
        idesc.label              = "pt_ml_ibuffer";
        idesc.size               = sizeof(uint) * cornell_indices.size();
        idesc.usage              = GPUBufferUsage::INDEX | GPUBufferUsage::STORAGE | GPUBufferUsage::MAP_WRITE | GPUBufferUsage::BLAS_INPUT;
        idesc.mapped_at_creation = true;
        cornell_ibuffer          = current_device.create_buffer(idesc);
        auto imapped             = cornell_ibuffer.get_mapped_range<uint>();
        std::memcpy(imapped.data, cornell_indices.data(), idesc.size);
        cornell_ibuffer.unmap();

        GPUBufferDescriptor edesc{};
        edesc.label              = "pt_ml_ebuffer";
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
        material.base_color  = Vector4(1.0f);
        material.metallic    = 0.0f;
        material.roughness   = 0.5f;
        material.custom_data = Vector4(0.0f, 1.5f, 0.0f, 0.0f);
        cornell_materials    = current_device.create_mapped_buffer("cornell_materials", GPUBufferUsage::STORAGE, &material, 1);

        view.render_extent        = {desc.width, desc.height};
        view.fov                  = 52.0f;
        view.near_plane           = 10.0f;
        view.far_plane            = 5000.0f;
        view.camera_position      = Vector3(-65.0f, 135.0f, -185.0f);
        view.projection           = glm::perspective(glm::radians(view.fov), float(desc.width) / float(desc.height), view.near_plane, view.far_plane);
        view.view                 = glm::lookAt(view.camera_position, Vector3(0.0f, 125.0f, 420.0f), Vector3(0.0f, 1.0f, 0.0f));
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
        bdesc.label = "pt_ml_blas";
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
        tdesc.label         = "pt_ml_tlas";
        tdesc.flags         = GPUBVHFlag::PREFER_FAST_TRACE;
        tdesc.max_instances = 1;
        cornell_tlas        = current_device.create_tlas(tdesc);

        auto blas_sizes = current_device.get_blas_sizes(cornell_blas);
        auto tlas_sizes = current_device.get_tlas_sizes(cornell_tlas);
        scratch_size    = std::max(blas_sizes.build_size, tlas_sizes.build_size);

        GPUBufferDescriptor sdesc{};
        sdesc.label           = "pt_ml_scratch";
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
                "samples_per_pixel = 1\n"
                "exposure = 0.28\n"
                "debug_mode = 0\n"
                "enable_restir_di = true\n"
                "restir_initial_candidates = 16\n"
                "restir_temporal_max_m = 20\n"
                "restir_spatial_neighbors = 4\n"
                "restir_spatial_radius = 16.0\n"
                "enable_restir_gi = true\n"
                "restir_gi_temporal_max_m = 16\n"
                "restir_gi_spatial_neighbors = 4\n"
                "restir_gi_spatial_radius = 16.0\n"
                "enable_denoiser = true\n"
                "denoiser_iterations = 4\n"));

        scheduler.init(current_device, 1);
    }

    explicit PathTracerMultiLightApp(const TestAppDescriptor& desc) : TestApp(desc)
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

    ~PathTracerMultiLightApp() override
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
TEST_CASE("rhi::vulkan::path_tracer_multilight" * doctest::description("ReSTIR DI Path Tracer Multi-Light Cornell Box"))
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
    PathTracerMultiLightApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::path_tracer_multilight" * doctest::description("ReSTIR DI Path Tracer Multi-Light Cornell Box"))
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
    PathTracerMultiLightApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::path_tracer_multilight" * doctest::description("ReSTIR DI Path Tracer Multi-Light Cornell Box"))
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
    PathTracerMultiLightApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::path_tracer_multilight" * doctest::description("ReSTIR DI Path Tracer Multi-Light Cornell Box"))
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
    PathTracerMultiLightApp(desc).run();
}
