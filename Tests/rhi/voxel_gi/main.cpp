#include "helper.h"
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/GBufferPass.h>
#include <Lyra/Rendering/Passes/VoxelGIPass.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>

using namespace lyra;

struct VoxelGIApp : public TestApp
{
    ResourceRetire              retire;
    Own<GeometryCache>          geo_cache;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    Own<RenderWorld>            render_world;
    World                       ecs_world;
    FrameGraph::Allocator       fg_allocator{&resource_retire};
    FrameArena                  arena;

    ShadowMapPass    shadow_pass;
    LightCullingPass light_culling_pass;
    GBufferPass      gbuffer_pass;
    ForwardPass      forward_pass;
    VoxelGIPass      voxel_gi_pass;
    TonemappingPass  tonemap_pass;

    explicit VoxelGIApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "Voxel GI skipped on SoftGPU to keep regression test duration fast";
            return;
        }

        auto& device = RHI::get_current_device();
        retire.init(3);
        arena.init(device);
        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();

        auto              sys_res = get_system_resources();
        RenderInitContext init_ctx{.device = device, .compiler = *compiler, .system_resources = &sys_res};
        REQUIRE(shadow_pass.init(init_ctx, {.depth_format = GPUTextureFormat::DEPTH32FLOAT, .cache = geometry_bind_group_cache}));
        REQUIRE(light_culling_pass.init(init_ctx));
        REQUIRE(gbuffer_pass.init(init_ctx, {.depth_format = GPUTextureFormat::DEPTH32FLOAT}));
        REQUIRE(forward_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = GPUTextureFormat::DEPTH32FLOAT, .cache = geometry_bind_group_cache}));
        REQUIRE(voxel_gi_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT}));
        REQUIRE(tonemap_pass.init(init_ctx, {.output_format = get_backbuffer_format()}));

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
        tonemap_pass.destroy();
        voxel_gi_pass.destroy();
        forward_pass.destroy();
        gbuffer_pass.destroy();
        light_culling_pass.destroy();
        shadow_pass.destroy();
        arena.destroy();
        retire.drain();
    }

    void setup_scene()
    {
        // 1. Camera viewing both sides of the separating plane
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

        // 2. Single warm point light on the left side (low enough to stay occluded from the ball)
        {
            auto  point_entity = ecs_world.create("LeftPointLight");
            auto& pl           = ecs_world.add_component<PointLight>(point_entity);
            pl.position        = Vector3(-2.0f, 1.5f, -0.5f);
            pl.color           = Vector3(1.0f, 0.88f, 0.72f);
            pl.intensity       = 40.0f;
            pl.falloff         = 16.0f;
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
            lw_xform.position = Vector3(-3.8f, 2.2f, -1.2f);
            lw_xform.scale    = Vector3(0.5f, 4.4f, 5.5f);
        }

        // 6. Central separating wall/plane blocking direct light from reaching the ball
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
        retire.tick();
        arena.tick();

        auto command = execute([&]() {
            auto cmd_desc  = GPUCommandBufferDescriptor{};
            cmd_desc.queue = GPUQueueType::DEFAULT;
            return device.create_command_buffer(cmd_desc);
        });

        if (desc.window) {
            command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
            command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
        }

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

        RendererCapabilities caps{};
        caps.features               = RendererCapabilityFlag::RASTERIZATION;
        caps.supported_primitives   = PrimitiveSupport::MESH;
        caps.max_directional_lights = 4;
        caps.max_local_lights       = 4096;
        render_world->extract(ecs_world, caps);

        auto& scene             = render_world->get_scene();
        scene.clear_color       = Vector4(0.0f, 0.0f, 0.0f, 1.0f);
        scene.ambient_color     = Vector3(0.0f);
        scene.ambient_intensity = 0.0f;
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

        const GPUExtent2D extent{desc.width, desc.height};
        RenderView        view = render_world->get_view();
        view.render_extent     = extent;

        ViewUniforms view_uniforms;
        view_uniforms.init(view, arena);

        SceneLighting scene_lighting;
        scene_lighting.init(scene, arena, device);

        // 1. Shadow maps
        auto s_data = shadow_pass.add(builder, view, scene);

        // 2. Clustered light culling
        auto culling_data = light_culling_pass.add(builder, view, scene, scene_lighting.lights_slice);

        // 3. Linear HDR color & depth via ForwardPass
        struct HDRAllocPassData
        {
            FrameGraphHandle<FrameGraphTexture> color;
        };
        auto hdr_alloc = builder.add_pass<HDRAllocPassData>(
            "HDRAllocPass",
            [&](HDRAllocPassData& data, FrameGraphPassBuilder& pass_builder) {
                auto hdr_desc   = GPUTextureDescriptor{};
                hdr_desc.label  = "voxel_gi_hdr_color";
                hdr_desc.size   = {extent.width, extent.height, 1};
                hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
                hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
            },
            [](const HDRAllocPassData&, FrameGraphResources&, FrameGraphContext*) {
            });

        ForwardPassParams fp_params{
            .color_target        = hdr_alloc.color,
            .depth_target        = {},
            .shadow_map          = s_data.shadow_map_array,
            .spot_shadow_maps    = s_data.spot_shadow_maps,
            .point_shadow_cubes  = s_data.point_shadow_cubes,
            .shadow_pass         = &shadow_pass,
            .cluster_grid_buffer = culling_data.cluster_grid_buffer,
            .light_index_list    = culling_data.light_index_list,
            .lights_slice        = scene_lighting.lights_slice,
            .cluster_grid_x      = culling_data.cluster_grid_x,
            .cluster_grid_y      = culling_data.cluster_grid_y,
            .cluster_grid_z      = culling_data.cluster_grid_z,
            .num_lights          = scene_lighting.total_light_count,
            .light_view_proj     = shadow_pass.get_light_view_proj(),
            .view                = view,
            .scene               = scene,
            .extent              = extent,
            .color_format        = GPUTextureFormat::RGBA16FLOAT,
            .depth_format        = GPUTextureFormat::DEPTH32FLOAT,
            .color_load_op       = GPULoadOp::CLEAR,
            .depth_load_op       = GPULoadOp::CLEAR,
        };
        auto fp_data = forward_pass.add(builder, fp_params);
        auto gb_data = gbuffer_pass.add(builder, view, scene, extent);

        // 4. Voxel GI Pass
        VoxelGIPassParams gi_params{};
        gi_params.color_target       = fp_data.color_target;
        gi_params.depth_target       = fp_data.depth_target;
        gi_params.normal_target      = gb_data.normal_roughness_metallic;
        gi_params.view               = view;
        gi_params.scene              = scene;
        gi_params.clipmap_resolution = 64;
        gi_params.cascade_count      = 3;
        gi_params.base_voxel_size    = 0.25f;
        gi_params.diffuse_intensity  = 2.0f;
        gi_params.specular_intensity = 0.8f;
        gi_params.max_trace_distance = 24.0f;
        gi_params.normal_offset      = 1.5f;
        gi_params.diffuse_cones      = 6;
        gi_params.enable_specular    = true;
        auto gi_data                 = voxel_gi_pass.add(builder, gi_params);

        // 5. Tonemap HDR -> LDR
        auto tm_data     = tonemap_pass.add(builder, gi_data.color_output, extent, {}, TonemappingSettings{}, GPUTextureFormat::RGBA8UNORM, color_target);
        auto final_color = tm_data.ldr_output;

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
