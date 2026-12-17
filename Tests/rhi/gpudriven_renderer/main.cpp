#include "helper.h"
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Transform.h>

struct RendererGPUDrivenApp : public TestApp
{
    RendererPlugin        plugin;
    RendererHandle        renderer_handle;
    ResourceRetire        retire;
    Own<GeometryCache>    geo_cache;
    Own<RenderWorld>      render_world;
    World                 ecs_world;
    FrameGraph::Allocator fg_allocator{&resource_retire};
    FrameArena            arena;

    explicit RendererGPUDrivenApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        auto& device = RHI::get_current_device();

        REQUIRE(plugin.load("lyra-gpudriven"));
        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        RendererDescriptor rdesc{};
        rdesc.device          = device;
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
            toml::parse("enable_hiz_culling = true\nenable_frustum_culling = true\nenable_two_phase_cull = true\nexposure = 0.45\n"));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);

        render_world = make_own<RenderWorld>(*geo_cache);

        setup_scene();
    }

    ~RendererGPUDrivenApp()
    {
        auto& device = RHI::get_current_device();
        device.wait();
        if (renderer_handle.valid()) {
            plugin.get_api()->delete_renderer(renderer_handle);
        }
    }

    void setup_scene()
    {
        // 1. Camera looking over a multi-instance GPU-driven showcase scene
        auto  cam_entity = ecs_world.create("MainCamera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 45.0f;
        cam.aspect       = float(desc.width) / float(desc.height);
        cam.near_plane   = 0.1f;
        cam.far_plane    = 150.0f;
        cam.projection   = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.0f, 3.8f, 7.5f);
        cam_xform.rotation = glm::quatLookAt(glm::normalize(Vector3(0.0f, 0.8f, 0.0f) - cam_xform.position), Vector3(0.0f, 1.0f, 0.0f));

        // 2. Directional Sun Light casting shadows
        auto  sun_entity   = ecs_world.create("Sun");
        auto& dir          = ecs_world.add_component<DirectionalLight>(sun_entity);
        dir.direction      = glm::normalize(Vector3(0.6f, -1.0f, -0.5f));
        dir.color          = Vector3(1.0f, 0.98f, 0.92f);
        dir.intensity      = 25000.0f;
        auto& sun          = ecs_world.add_component<Sun>(sun_entity);
        sun.angular_radius = 0.005f;

        // 3. Procedural Ground Plane
        {
            auto  e     = ecs_world.create("Ground");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_PLANE_GUID);
            m.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.0f, 0.0f, 0.0f);
            xf.scale    = Vector3(1.6f, 1.0f, 1.6f);
        }

        // 4. Foreground Occluder Wall (demonstrates Hi-Z occlusion culling for objects behind it)
        {
            auto  e     = ecs_world.create("OccluderWall");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.0f, 0.75f, 2.2f);
            xf.scale    = Vector3(2.2f, 1.5f, 0.4f);
        }

        // 5. Multi-instance grid (5x5 = 25 instances, alternating cubes & spheres across materials)
        for (int gz = 0; gz < 5; ++gz) {
            for (int gx = 0; gx < 5; ++gx) {
                bool  is_sphere = ((gx + gz) % 2) == 1;
                auto  e         = ecs_world.create("GridInstance");
                auto& m         = ecs_world.add_component<Mesh>(e);
                m.mesh          = MeshAssetHandle(is_sphere ? PROCEDURAL_SPHERE_GUID : PROCEDURAL_CUBE_GUID);
                m.material      = MaterialAssetHandle(is_sphere ? PROCEDURAL_MATERIAL_SPHERE_GUID : PROCEDURAL_MATERIAL_CUBE_GUID);
                auto& xf        = ecs_world.add_component<TransformLocal>(e);
                float px        = (gx - 2) * 1.45f;
                float pz        = (gz - 2) * 1.45f - 1.2f;
                xf.position     = Vector3(px, 0.45f, pz);
                xf.rotation     = glm::angleAxis(glm::radians(float((gx * 17 + gz * 29) % 90)), Vector3(0.0f, 1.0f, 0.0f));
                xf.scale        = Vector3(0.85f);
            }
        }

        // 6. Occluded instances tucked directly behind the foreground occluder wall
        for (int i = 0; i < 4; ++i) {
            auto  e     = ecs_world.create("OccludedSphere");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_SPHERE_GUID);
            m.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_SPHERE_GUID);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3((i - 1.5f) * 0.65f, 0.5f, 0.8f);
            xf.scale    = Vector3(0.7f);
        }

        // 7. Off-frustum instances behind the camera (exercising GPU frustum culling)
        for (int i = 0; i < 4; ++i) {
            auto  e     = ecs_world.create("OffFrustumCube");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3((i - 1.5f) * 2.0f, 1.0f, 16.0f);
            xf.scale    = Vector3(1.0f);
        }
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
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

        auto api = plugin.get_api();

        // Update world transforms
        auto update_xform = [&](Entity e) {
            if (auto tl = ecs_world.registry.try_get<TransformLocal>(e)) {
                Matrix4x4 t = glm::translate(Matrix4x4(1.0f), tl->position);
                Matrix4x4 r = Matrix4x4(glm::mat4_cast(tl->rotation));
                Matrix4x4 s = glm::scale(Matrix4x4(1.0f), tl->scale);
                ecs_world.add_component<TransformWorld>(e, TransformWorld{.xform = t * r * s});
            }
        };
        for (auto [entity] : ecs_world.registry.storage<Entity>().each()) {
            update_xform(entity);
        }

        render_world->extract(ecs_world, api->get_capabilities());

        // Build frame graph
        FrameGraphBuilder builder;

        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        struct DepthAllocData
        {
            FrameGraphHandle<FrameGraphTexture> depth;
        };
        auto depth_alloc = builder.add_pass<DepthAllocData>(
            "GPUDrivenTestDepthAlloc",
            [&](DepthAllocData& data, FrameGraphPassBuilder& pass_builder) {
                auto ddesc   = GPUTextureDescriptor{};
                ddesc.label  = "gpudriven_test_depth";
                ddesc.size   = {desc.width, desc.height, 1};
                ddesc.format = GPUTextureFormat::DEPTH32FLOAT;
                ddesc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.depth   = pass_builder.create<FrameGraphTexture>(ddesc);
            },
            [](const DepthAllocData&, FrameGraphResources&, FrameGraphContext*) {
            });

        RenderView view    = render_world->get_view();
        view.render_extent = {desc.width, desc.height};

        ViewUniforms view_uniforms;
        view_uniforms.init(view, arena);

        SceneLighting scene_lighting;
        scene_lighting.init(render_world->get_scene(), arena, device);

        RenderFrameOutputs outputs{};
        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = render_world->get_scene(),
            .view_uniforms  = &view_uniforms,
            .scene_lighting = &scene_lighting,
            .color_target   = color_target,
            .depth_target   = depth_alloc.depth,
            .color_format   = get_backbuffer_format(),
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = {desc.width, desc.height},
            .display_extent = {desc.width, desc.height},
            .outputs        = &outputs,
        };

        auto final_color = api->build_frame(renderer_handle, ctx);

        // Final present / postprocessing pass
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

        auto graph  = builder.build();
        auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms, &scene_lighting};
        graph->execute(&fg_ctx, &fg_allocator);
        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::gpudriven_renderer" * doctest::description("GPUDriven renderer rendering procedural scene"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    RendererGPUDrivenApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::gpudriven_renderer" * doctest::description("GPUDriven renderer rendering procedural scene"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    RendererGPUDrivenApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::gpudriven_renderer" * doctest::description("GPUDriven renderer rendering procedural scene"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    RendererGPUDrivenApp(desc).run();
}
#endif

// SoftGPU's Slang cpp target does not support compute atomics / groupshared barriers
// required by MaterialClassify.slang; skip until SoftGPU compute support lands.
TEST_CASE("rhi::softgpu::gpudriven_renderer" * doctest::description("GPUDriven renderer rendering procedural scene") * doctest::skip(true))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    RendererGPUDrivenApp(desc).run();
}
