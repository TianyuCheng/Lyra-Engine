#include "helper.h"
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/GBufferPass.h>
#include <Lyra/Rendering/Passes/SSGIPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Transform.h>

using namespace lyra;

struct SSGIApp : public TestApp
{
    ResourceRetire              retire;
    Own<GeometryCache>          geo_cache;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    Own<RenderWorld>            render_world;
    World                       ecs_world;
    FrameGraph::Allocator       fg_allocator;
    FrameArena                  arena;

    ShadowMapPass    shadow_pass;
    LightCullingPass light_culling_pass;
    GBufferPass      gbuffer_pass;
    ForwardPass      forward_pass;
    SSGIPass         ssgi_pass;
    TonemappingPass  tonemap_pass;

    explicit SSGIApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (desc.backend == RHIBackend::SOFTGPU) {
            skipped     = true;
            skip_reason = "SSGI skipped on SoftGPU to keep regression test duration fast";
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
        REQUIRE(ssgi_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT}));
        REQUIRE(tonemap_pass.init(init_ctx, {.output_format = get_backbuffer_format()}));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);

        render_world = make_own<RenderWorld>(*geo_cache);
        setup_scene();
    }

    ~SSGIApp() override
    {
        if (skipped) {
            return;
        }
        auto& device = RHI::get_current_device();
        device.wait();
        tonemap_pass.destroy();
        ssgi_pass.destroy();
        forward_pass.destroy();
        gbuffer_pass.destroy();
        light_culling_pass.destroy();
        shadow_pass.destroy();
        arena.destroy();
        retire.drain();
    }

    void setup_scene()
    {
        // Register classic matte Cornell Box materials
        constexpr AssetID CORNELL_WHITE_MAT = 0xC04E110000000001ULL;
        constexpr AssetID CORNELL_RED_MAT   = 0xC04E110000000002ULL;
        constexpr AssetID CORNELL_GREEN_MAT = 0xC04E110000000003ULL;

        auto make_matte = [](Vector3 albedo) {
            MaterialAsset m{};
            m.base_color_factor = Vector4(albedo, 1.0f);
            m.roughness_factor  = 0.92f;
            m.metallic_factor   = 0.0f;
            m.shader_id         = "lyra:Standard";
            m.shading_model_id  = BuiltinShadingModels::STANDARD;
            return m;
        };
        render_world->register_material(CORNELL_WHITE_MAT, make_matte(Vector3(0.73f, 0.73f, 0.73f)));
        render_world->register_material(CORNELL_RED_MAT, make_matte(Vector3(0.63f, 0.065f, 0.05f)));
        render_world->register_material(CORNELL_GREEN_MAT, make_matte(Vector3(0.14f, 0.45f, 0.091f)));

        auto  cam_entity = ecs_world.create("MainCamera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 40.0f;
        cam.aspect       = float(desc.width) / float(desc.height);
        cam.near_plane   = 0.1f;
        cam.far_plane    = 100.0f;
        cam.projection   = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.0f, 2.75f, 8.2f);
        cam_xform.rotation = glm::quatLookAt(glm::normalize(Vector3(0.0f, 2.75f, 0.0f) - cam_xform.position), Vector3(0.0f, 1.0f, 0.0f));

        // Warm ceiling point light centered in the Cornell Box
        {
            auto  point_entity = ecs_world.create("CeilingPointLight");
            auto& pl           = ecs_world.add_component<PointLight>(point_entity);
            pl.position        = Vector3(0.0f, 5.1f, 0.2f);
            pl.color           = Vector3(1.0f, 0.92f, 0.80f);
            pl.intensity       = 22.0f;
            pl.falloff         = 20.0f;
        }

        // Floor (5.5m x 5.5m)
        {
            auto  e     = ecs_world.create("Floor");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_PLANE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_WHITE_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.0f, 0.0f, 0.0f);
            xf.scale    = Vector3(5.6f, 1.0f, 5.6f);
        }

        // Ceiling
        {
            auto  e     = ecs_world.create("Ceiling");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_WHITE_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.0f, 5.5f, 0.0f);
            xf.scale    = Vector3(5.8f, 0.2f, 5.8f);
        }

        // Back wall
        {
            auto  e     = ecs_world.create("BackWall");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_WHITE_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.0f, 2.75f, -2.75f);
            xf.scale    = Vector3(5.8f, 5.6f, 0.2f);
        }

        // Left wall (Red)
        {
            auto  e     = ecs_world.create("LeftWall");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_RED_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(-2.75f, 2.75f, 0.0f);
            xf.scale    = Vector3(0.2f, 5.6f, 5.8f);
        }

        // Right wall (Green)
        {
            auto  e     = ecs_world.create("RightWall");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_GREEN_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(2.75f, 2.75f, 0.0f);
            xf.scale    = Vector3(0.2f, 5.6f, 5.8f);
        }

        // Tall block (left-back)
        {
            auto  e     = ecs_world.create("TallBlock");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_WHITE_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(-0.95f, 1.65f, -0.75f);
            xf.rotation = glm::angleAxis(glm::radians(-18.0f), Vector3(0.0f, 1.0f, 0.0f));
            xf.scale    = Vector3(1.65f, 3.3f, 1.65f);
        }

        // Short block (right-front)
        {
            auto  e     = ecs_world.create("ShortBlock");
            auto& m     = ecs_world.add_component<Mesh>(e);
            m.mesh      = MeshAssetHandle(PROCEDURAL_CUBE_GUID);
            m.material  = MaterialAssetHandle(CORNELL_WHITE_MAT);
            auto& xf    = ecs_world.add_component<TransformLocal>(e);
            xf.position = Vector3(0.95f, 0.825f, 0.85f);
            xf.rotation = glm::angleAxis(glm::radians(18.0f), Vector3(0.0f, 1.0f, 0.0f));
            xf.scale    = Vector3(1.65f, 1.65f, 1.65f);
        }
    }

    void render(const GPUSurfaceTexture& backbuffer) override
    {
        if (skipped) {
            return;
        }
        auto& device = RHI::get_current_device();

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
        caps.features               = RendererFeature::RASTERIZATION;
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

        const uint accumulation_frames = 16;
        for (uint frame_i = 0; frame_i < accumulation_frames; ++frame_i) {
            retire.tick();
            arena.tick();

            auto command = execute([&]() {
                auto cmd_desc  = GPUCommandBufferDescriptor{};
                cmd_desc.queue = GPUQueueType::DEFAULT;
                return device.create_command_buffer(cmd_desc);
            });

            if (desc.window && frame_i == accumulation_frames - 1) {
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

            const GPUExtent2D extent{desc.width, desc.height};
            RenderView        view = render_world->get_view();
            view.render_extent     = extent;

            ViewUniforms view_uniforms;
            view_uniforms.init(view, arena);

            SceneLighting scene_lighting;
            scene_lighting.init(scene, arena, device);

            auto s_data       = shadow_pass.add(builder, view, scene);
            auto culling_data = light_culling_pass.add(builder, view, scene, scene_lighting.lights_slice);

            struct HDRAllocPassData
            {
                FrameGraphHandle<FrameGraphTexture> color;
            };
            auto hdr_alloc = builder.add_pass<HDRAllocPassData>(
                "HDRAllocPass",
                [&](HDRAllocPassData& data, FrameGraphPassBuilder& pass_builder) {
                    auto hdr_desc   = GPUTextureDescriptor{};
                    hdr_desc.label  = "ssgi_hdr_color";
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

            SSGIPassParams ssgi_params{};
            ssgi_params.color_target       = fp_data.color_target;
            ssgi_params.depth_target       = fp_data.depth_target;
            ssgi_params.normal_target      = gb_data.normal_roughness_metallic;
            ssgi_params.albedo_target      = gb_data.albedo_occlusion;
            ssgi_params.view               = view;
            ssgi_params.radius             = 3.6f;
            ssgi_params.thickness          = 0.5f;
            ssgi_params.ao_intensity       = 0.8f;
            ssgi_params.indirect_intensity = 1.8f;
            ssgi_params.temporal_blend     = 0.90f;
            ssgi_params.num_directions     = 8u;
            ssgi_params.num_steps          = 16u;
            auto ssgi_data                 = ssgi_pass.add(builder, ssgi_params);

            auto tm_data     = tonemap_pass.add(builder, ssgi_data.color_output, extent, {}, TonemappingSettings{}, GPUTextureFormat::RGBA8UNORM, color_target);
            auto final_color = tm_data.ldr_output;

            if (frame_i == accumulation_frames - 1) {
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

            auto graph  = builder.build();
            auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms, &scene_lighting};
            graph->execute(&fg_ctx, &fg_allocator);
            command.submit();
            device.wait();
        }
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::ssgi" * doctest::description("GTAO + Screen-Space GI with temporal & bilateral denoising"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SSGIApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::ssgi" * doctest::description("GTAO + Screen-Space GI with temporal & bilateral denoising"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SSGIApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::ssgi" * doctest::description("GTAO + Screen-Space GI with temporal & bilateral denoising"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    SSGIApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::ssgi" * doctest::description("GTAO + Screen-Space GI with temporal & bilateral denoising"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    SSGIApp(desc).run();
}
