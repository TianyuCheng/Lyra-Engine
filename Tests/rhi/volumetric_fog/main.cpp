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
#include <Lyra/Components/VolumeMedium.h>

using namespace lyra;

struct VolumetricFogApp : public TestApp
{
    RendererPlugin        plugin;
    RendererHandle        renderer_handle;
    ResourceRetire        retire;
    Own<GeometryCache>    geo_cache;
    Own<RenderWorld>      render_world;
    World                 ecs_world;
    FrameGraph::Allocator fg_allocator{&resource_retire};
    FrameArena            arena;

    explicit VolumetricFogApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "Froxel volumetric fog skipped on SoftGPU to keep regression test duration fast";
            return;
        }

        auto& device = RHI::get_current_device();

        REQUIRE(plugin.load("lyra-forward"));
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

        api->configure(renderer_handle, toml::parse(R"(
            enable_shadows = true
            exposure = 0.85

            [features.Fog]
            enabled = true
            global_density = 0.0
            max_fog_distance = 55.0
            temporal_blend = 0.0
            depth_slices = 64
        )"));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);

        render_world = make_own<RenderWorld>(*geo_cache);

        setup_scene();
    }

    ~VolumetricFogApp() override
    {
        if (skipped) return;
        auto& device = RHI::get_current_device();
        device.wait();
        if (renderer_handle.valid()) {
            plugin.get_api()->delete_renderer(renderer_handle);
        }
    }

    void setup_scene()
    {
        // 1. Camera looking down a corridor of pillars
        auto  cam_entity = ecs_world.create("MainCamera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 50.0f;
        cam.aspect       = float(desc.width) / float(desc.height);
        cam.near_plane   = 0.1f;
        cam.far_plane    = 100.0f;
        cam.projection   = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.0f, 2.2f, 4.0f);
        cam_xform.rotation = glm::quatLookAt(glm::normalize(Vector3(0.0f, 1.5f, -15.0f) - cam_xform.position), Vector3(0.0f, 1.0f, 0.0f));

        // 2. Subtle cool moonlight grazing through the corridor (no Sun/skybox)
        auto  sun_entity = ecs_world.create("MoonLight");
        auto& dir        = ecs_world.add_component<DirectionalLight>(sun_entity);
        dir.direction    = glm::normalize(Vector3(0.35f, -0.45f, 0.82f));
        dir.color        = Vector3(0.45f, 0.60f, 0.90f);
        dir.intensity    = 2.0f;

        // 3. Warm orange point light in the near-midground
        {
            auto  pl_entity = ecs_world.create("WarmPointLight");
            auto& pl        = ecs_world.add_component<PointLight>(pl_entity);
            pl.position     = Vector3(-2.0f, 2.2f, -6.0f);
            pl.color        = Vector3(1.0f, 0.48f, 0.14f);
            pl.intensity    = 45.0f;
            pl.falloff      = 22.0f;
        }

        // 4. Cool cyan point light deeper in the corridor
        {
            auto  pl_entity = ecs_world.create("CoolPointLight");
            auto& pl        = ecs_world.add_component<PointLight>(pl_entity);
            pl.position     = Vector3(2.2f, 2.2f, -15.0f);
            pl.color        = Vector3(0.22f, 0.70f, 1.0f);
            pl.intensity    = 65.0f;
            pl.falloff      = 26.0f;
        }

        // 5. Participating Media: Global height fog
        {
            auto  fog_entity  = ecs_world.create("GlobalHeightFog");
            auto& vm          = ecs_world.add_component<VolumeMedium>(fog_entity);
            vm.shape          = VolumeShape::GLOBAL;
            vm.albedo         = Vector3(0.85f, 0.90f, 0.96f);
            vm.density        = 0.032f;
            vm.anisotropy     = 0.65f;
            vm.height_falloff = 0.18f;
            vm.base_height    = 0.0f;
        }

        // 6. Ground plane
        {
            auto  ground_entity   = ecs_world.create("Ground");
            auto& ground_mesh     = ecs_world.add_component<Mesh>(ground_entity);
            ground_mesh.mesh      = MeshAssetHandle(PROCEDURAL_PLANE_GUID);
            ground_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& ground_xform    = ecs_world.add_component<TransformLocal>(ground_entity);
            ground_xform.position = Vector3(0.0f, 0.0f, -15.0f);
            ground_xform.scale    = Vector3(8.0f, 1.0f, 12.0f);
        }

        // 7. Staggered pillars receding into the fog
        const float z_positions[] = {-1.5f, -6.5f, -12.0f, -18.5f, -26.0f};
        for (int i = 0; i < 5; ++i) {
            for (int side = -1; side <= 1; side += 2) {
                auto  pillar  = ecs_world.create("Pillar");
                auto& mesh    = ecs_world.add_component<Mesh>(pillar);
                mesh.mesh     = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
                mesh.material = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID);
                auto& xf      = ecs_world.add_component<TransformLocal>(pillar);
                xf.position   = Vector3(static_cast<float>(side) * 3.2f, 2.0f, z_positions[i]);
                xf.scale      = Vector3(0.9f, 4.0f, 0.9f);
            }
        }

        // 8. Center foreground sphere for contrast
        {
            auto  sphere_entity   = ecs_world.create("Sphere");
            auto& sphere_mesh     = ecs_world.add_component<Mesh>(sphere_entity);
            sphere_mesh.mesh      = MeshAssetHandle(PROCEDURAL_SPHERE_GUID);
            sphere_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_SPHERE_GUID);
            auto& sphere_xform    = ecs_world.add_component<TransformLocal>(sphere_entity);
            sphere_xform.position = Vector3(0.0f, 0.8f, -4.0f);
            sphere_xform.scale    = Vector3(1.4f);
        }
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

        auto api = plugin.get_api();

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
        auto& scene             = render_world->get_scene();
        scene.clear_color       = Vector4(0.015f, 0.02f, 0.035f, 1.0f);
        scene.ambient_color     = Vector3(0.08f, 0.11f, 0.16f);
        scene.ambient_intensity = 1.2f;

        FrameGraphBuilder builder;

        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        RenderView view    = render_world->get_view();
        view.render_extent = {desc.width, desc.height};

        ViewUniforms view_uniforms;
        view_uniforms.init(view, arena);

        SceneLighting scene_lighting;
        scene_lighting.init(scene, arena, device);

        RenderFrameOutputs outputs{};
        RenderFrameContext ctx{
            .builder        = builder,
            .view           = view,
            .scene          = scene,
            .view_uniforms  = &view_uniforms,
            .scene_lighting = &scene_lighting,
            .color_target   = color_target,
            .depth_target   = {},
            .color_format   = get_backbuffer_format(),
            .depth_format   = GPUTextureFormat::DEPTH32FLOAT,
            .render_extent  = {desc.width, desc.height},
            .display_extent = {desc.width, desc.height},
            .outputs        = &outputs,
        };

        auto final_color = api->build_frame(renderer_handle, ctx);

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
TEST_CASE("rhi::vulkan::volumetric_fog" * doctest::description("Froxel volumetric fog with VolumeMedium primitives, local lights, and receding pillars"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VolumetricFogApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::volumetric_fog" * doctest::description("Froxel volumetric fog with VolumeMedium primitives, local lights, and receding pillars"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VolumetricFogApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::volumetric_fog" * doctest::description("Froxel volumetric fog with VolumeMedium primitives, local lights, and receding pillars"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VolumetricFogApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::volumetric_fog" * doctest::description("Froxel volumetric fog with VolumeMedium primitives, local lights, and receding pillars"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    VolumetricFogApp(desc).run();
}
