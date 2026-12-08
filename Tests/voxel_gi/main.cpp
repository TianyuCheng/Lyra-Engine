#include "helper.h"
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Transform.h>

using namespace lyra;

struct VoxelGIApp : public TestApp
{
    RendererPlugin        plugin;
    RendererHandle        renderer_handle;
    ResourceRetire        retire;
    Own<GeometryCache>    geo_cache;
    Own<RenderWorld>      render_world;
    World                 ecs_world;
    FrameGraph::Allocator fg_allocator;
    FrameArena            arena;

    explicit VoxelGIApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "Voxel GI skipped on SoftGPU to keep regression test duration fast";
            return;
        }

        auto& device = RHI::get_current_device();

        REQUIRE(plugin.load("lyra-forward"));
        auto api = plugin.get_api();
        REQUIRE(api != nullptr);

        RendererDescriptor rdesc{};
        rdesc.device         = device;
        rdesc.compiler       = *compiler;
        rdesc.initial_extent = {desc.width, desc.height};
        rdesc.color_format   = get_backbuffer_format();
        rdesc.depth_format   = GPUTextureFormat::DEPTH32FLOAT;
        REQUIRE(api->create_renderer(renderer_handle, rdesc));
        REQUIRE(renderer_handle.valid());

        api->configure(renderer_handle, toml::parse(R"(
            enable_shadows = true
            exposure = 1.0

            [features.VoxelGI]
            enabled = true
            clipmap_resolution = 64
            cascade_count = 3
            base_voxel_size = 0.25
            diffuse_intensity = 2.0
            specular_intensity = 0.8
            max_trace_distance = 24.0
            normal_offset = 1.5
            diffuse_cones = 6
            enable_specular = true
        )"));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);

        render_world = make_own<RenderWorld>(*geo_cache);

        setup_scene();
    }

    ~VoxelGIApp() override
    {
        if (skipped) {
            return;
        }
        auto& device = RHI::get_current_device();
        device.wait();
        if (renderer_handle.valid()) {
            plugin.get_api()->delete_renderer(renderer_handle);
        }
    }

    void setup_scene()
    {
        // 1. Camera viewing both sides of the separating plane:
        //    Left side has the light + red-orange bounce wall; Right side has the ball in complete direct shadow.
        auto  cam_entity = ecs_world.create("MainCamera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 48.0f;
        cam.aspect       = float(desc.width) / float(desc.height);
        cam.near_plane   = 0.1f;
        cam.far_plane    = 100.0f;
        cam.projection   = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.4f, 2.6f, 6.2f);
        cam_xform.rotation = glm::quatLookAt(glm::normalize(Vector3(0.0f, 1.0f, -1.5f) - cam_xform.position), Vector3(0.0f, 1.0f, 0.0f));

        // 2. Single warm spotlight on the left side, aimed down-left onto the red-orange wall and left floor.
        //    No sunlight anywhere in the scene.
        {
            auto  spot_entity = ecs_world.create("LeftSpotLight");
            auto& sl          = ecs_world.add_component<SpotLight>(spot_entity);
            sl.position       = Vector3(-2.0f, 2.8f, -0.5f);
            sl.direction      = glm::normalize(Vector3(-0.65f, -0.75f, -0.15f));
            sl.color          = Vector3(1.0f, 0.88f, 0.72f);
            sl.intensity      = 350.0f;
            sl.falloff        = 16.0f;
            sl.angle          = Vector2(0.45f, 0.85f);
        }

        // 3. Neutral light-gray ground plane
        {
            auto  ground_entity   = ecs_world.create("Ground");
            auto& ground_mesh     = ecs_world.add_component<Mesh>(ground_entity);
            ground_mesh.mesh      = MeshAssetHandle(PROCEDURAL_PLANE_GUID);
            ground_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& ground_xform    = ecs_world.add_component<TransformLocal>(ground_entity);
            ground_xform.position = Vector3(0.0f, 0.0f, -1.5f);
            ground_xform.scale    = Vector3(8.0f, 1.0f, 8.0f);
        }

        // 4. Neutral gray back wall
        {
            auto  wall_entity   = ecs_world.create("BackWall");
            auto& wall_mesh     = ecs_world.add_component<Mesh>(wall_entity);
            wall_mesh.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            wall_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& wall_xform    = ecs_world.add_component<TransformLocal>(wall_entity);
            wall_xform.position = Vector3(0.0f, 2.2f, -4.5f);
            wall_xform.scale    = Vector3(10.0f, 4.4f, 0.4f);
        }

        // 5. Left bounce wall (red-orange) receiving direct spotlight
        {
            auto  left_wall   = ecs_world.create("LeftBounceWall");
            auto& lw_mesh     = ecs_world.add_component<Mesh>(left_wall);
            lw_mesh.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            lw_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_CUBE_GUID);
            auto& lw_xform    = ecs_world.add_component<TransformLocal>(left_wall);
            lw_xform.position = Vector3(-3.8f, 2.0f, -1.2f);
            lw_xform.scale    = Vector3(0.5f, 4.0f, 5.5f);
        }

        // 6. Central separating wall/plane blocking all direct light from reaching the ball
        {
            auto  div_entity   = ecs_world.create("SeparatingPlane");
            auto& div_mesh     = ecs_world.add_component<Mesh>(div_entity);
            div_mesh.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            div_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& div_xform    = ecs_world.add_component<TransformLocal>(div_entity);
            div_xform.position = Vector3(-0.3f, 1.15f, -1.4f);
            div_xform.scale    = Vector3(0.25f, 2.3f, 5.0f);
        }

        // 7. Ball on the right side of the separating plane (receives zero direct light, only indirect GI)
        {
            auto  sphere_entity   = ecs_world.create("Ball");
            auto& sphere_mesh     = ecs_world.add_component<Mesh>(sphere_entity);
            sphere_mesh.mesh      = MeshAssetHandle(PROCEDURAL_SPHERE_GUID);
            sphere_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
            auto& sphere_xform    = ecs_world.add_component<TransformLocal>(sphere_entity);
            sphere_xform.position = Vector3(1.6f, 0.9f, -1.2f);
            sphere_xform.scale    = Vector3(1.6f);
        }
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        if (skipped) {
            return;
        }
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
        scene.clear_color       = Vector4(0.01f, 0.01f, 0.015f, 1.0f);
        scene.ambient_color     = Vector3(0.0f);
        scene.ambient_intensity = 0.0f;
        // Minimal non-zero SH0 so Forward.slang stays dark without triggering its sun_intensity*0.15 fallback
        scene.env_sh.fill(Vector4(0.0f));
        scene.env_sh[0] = Vector4(0.001f, 0.001f, 0.0015f, 0.0f);
        if (!scene.local_lights.empty()) {
            scene.local_lights[0].cast_shadows = true;
        }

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

        auto final_color = api->render(renderer_handle, ctx);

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
TEST_CASE("rhi::vulkan::voxel_gi" * doctest::description("Cascaded 3D voxel clipmap injection, anisotropic mipmapping, and cone tracing"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VoxelGIApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::voxel_gi" * doctest::description("Cascaded 3D voxel clipmap injection, anisotropic mipmapping, and cone tracing"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VoxelGIApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::voxel_gi" * doctest::description("Cascaded 3D voxel clipmap injection, anisotropic mipmapping, and cone tracing"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    VoxelGIApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::voxel_gi" * doctest::description("Cascaded 3D voxel clipmap injection, anisotropic mipmapping, and cone tracing"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    VoxelGIApp(desc).run();
}
