#include "helper.h"
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/MaterialTextureTable.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>
#include <Lyra/Rendering/Passes/ForwardPass.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>
#include <Lyra/Rendering/Passes/LightCullingPass.h>
#include <Lyra/Rendering/Passes/SkyPass.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>
#include <Lyra/Rendering/GeometryBindGroupCache.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Sun.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/Transform.h>

static constexpr AssetID TEX_CHECKER_GUID  = 0x7E00000000000001ULL;
static constexpr AssetID TEX_GRADIENT_GUID = 0x7E00000000000002ULL;
static constexpr AssetID TEX_MR_STRIP_GUID = 0x7E00000000000003ULL;

struct TexturedMaterialsApp : public TestApp
{
    ShadowMapPass               shadow_pass;
    LightCullingPass            light_culling_pass;
    SkyPass                     skybox_pass;
    ForwardPass                 forward_pass;
    TonemappingPass             tonemap_pass;
    Ref<GeometryBindGroupCache> geometry_bind_group_cache;
    ResourceRetire              retire;
    Own<GeometryCache>          geo_cache;
    Own<RenderWorld>            render_world;
    World                       ecs_world;
    FrameGraph::Allocator       fg_allocator;
    FrameArena                  arena;

    MaterialTextureTable              tex_table;
    Array<GPUTexture, 3>              proc_textures;
    Array<GPUTextureView, 3>          proc_views;
    HashMap<AssetID, Vector<uint8_t>> packed_material_bytes;

    explicit TexturedMaterialsApp(const TestAppDescriptor& desc) : TestApp(desc)
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();

        geometry_bind_group_cache = make_ref<GeometryBindGroupCache>();
        auto              sys_res = get_system_resources();
        RenderInitContext init_ctx{.device = device, .compiler = *compiler, .system_resources = &sys_res};
        REQUIRE(forward_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = GPUTextureFormat::DEPTH32FLOAT, .cache = geometry_bind_group_cache}));
        REQUIRE(shadow_pass.init(init_ctx, {.depth_format = GPUTextureFormat::DEPTH32FLOAT, .cache = geometry_bind_group_cache}));
        REQUIRE(light_culling_pass.init(init_ctx));
        REQUIRE(skybox_pass.init(init_ctx, {.color_format = GPUTextureFormat::RGBA16FLOAT, .depth_format = GPUTextureFormat::DEPTH32FLOAT}));
        REQUIRE(tonemap_pass.init(init_ctx, {.output_format = get_backbuffer_format()}));
        REQUIRE(tex_table.init(device, get_system_resources()));

        geo_cache = make_own<GeometryCache>(retire);
        init_procedural_meshes(*geo_cache);

        render_world = make_own<RenderWorld>(*geo_cache);

        setup_textures();
        setup_scene();
    }

    ~TexturedMaterialsApp() override
    {
        if (skipped) return;

        auto& device = RHI::get_current_device();
        device.wait();
        tex_table.destroy();
        for (auto& v : proc_views) {
            if (v.valid()) v.destroy();
        }
        for (auto& t : proc_textures) {
            if (t.valid()) t.destroy();
        }
        skybox_pass.destroy();
        tonemap_pass.destroy();
        forward_pass.destroy();
        shadow_pass.destroy();
        light_culling_pass.destroy();
        if (geometry_bind_group_cache) {
            geometry_bind_group_cache->destroy();
            geometry_bind_group_cache.reset();
        }
    }

    void upload_rgba8_texture(uint slot_idx, CString label, uint width, uint height, const Vector<uint8_t>& rgba)
    {
        auto& device = RHI::get_current_device();

        auto tdesc              = GPUTextureDescriptor{};
        tdesc.label             = label;
        tdesc.size              = {width, height, 1};
        tdesc.dimension         = GPUTextureDimension::x2D;
        tdesc.format            = GPUTextureFormat::RGBA8UNORM;
        tdesc.usage             = GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_DST;
        proc_textures[slot_idx] = device.create_texture(tdesc);
        REQUIRE(proc_textures[slot_idx].valid());

        proc_views[slot_idx] = proc_textures[slot_idx].create_view();
        REQUIRE(proc_views[slot_idx].valid());

        const uint row_pitch     = ((width * 4u) + 255u) & ~255u;
        auto       sdesc         = GPUBufferDescriptor{};
        sdesc.label              = "textured_materials_staging";
        sdesc.size               = static_cast<GPUSize64>(row_pitch) * height;
        sdesc.usage              = GPUBufferUsage::COPY_SRC | GPUBufferUsage::MAP_WRITE;
        sdesc.mapped_at_creation = true;
        auto staging             = device.create_buffer(sdesc);
        REQUIRE(staging.valid());

        if (auto range = staging.get_mapped_range<uint8_t>(); range.data) {
            for (uint y = 0; y < height; ++y) {
                std::memcpy(range.data + y * row_pitch, rgba.data() + y * width * 4u, width * 4u);
            }
        }
        staging.unmap();

        auto cdesc  = GPUCommandBufferDescriptor{};
        cdesc.label = "textured_materials_upload_cmd";
        cdesc.queue = GPUQueueType::DEFAULT;
        auto cmd    = device.create_command_buffer(cdesc);
        cmd.resource_barrier(state_transition(proc_textures[slot_idx], undefined_texture_state(), copy_dst_texture_state()));

        GPUTexelCopyBufferInfo src{};
        src.buffer         = staging.handle;
        src.offset         = 0;
        src.bytes_per_row  = row_pitch;
        src.rows_per_image = height;

        GPUTexelCopyTextureInfo dst{};
        dst.texture   = proc_textures[slot_idx].handle;
        dst.aspect    = GPUTextureAspect::COLOR;
        dst.mip_level = 0;
        dst.origin    = {0, 0, 0};

        cmd.copy_buffer_to_texture(src, dst, {width, height, 1});
        cmd.resource_barrier(state_transition(proc_textures[slot_idx], copy_dst_texture_state(), shader_resource_texture_state(GPUBarrierSync::ALL_SHADING)));
        cmd.submit();
        device.wait();
        staging.destroy();
    }

    void setup_textures()
    {
        constexpr uint W = 64;
        constexpr uint H = 64;

        // 1. High-contrast crimson / warm-cream checkerboard albedo
        Vector<uint8_t> checker(W * H * 4u);
        for (uint y = 0; y < H; ++y) {
            for (uint x = 0; x < W; ++x) {
                bool on          = (((x / 8u) + (y / 8u)) & 1u) == 0u;
                uint idx         = (y * W + x) * 4u;
                checker[idx + 0] = on ? 220u : 245u;
                checker[idx + 1] = on ? 40u : 235u;
                checker[idx + 2] = on ? 55u : 205u;
                checker[idx + 3] = 255u;
            }
        }
        upload_rgba8_texture(0, "tex_checker", W, H, checker);
        CHECK_NE(tex_table.register_texture(TEX_CHECKER_GUID, proc_views[0].handle), MaterialTextureTable::INVALID_TEXTURE_INDEX);

        // 2. Smooth UV RGB gradient albedo
        Vector<uint8_t> gradient(W * H * 4u);
        for (uint y = 0; y < H; ++y) {
            for (uint x = 0; x < W; ++x) {
                uint idx          = (y * W + x) * 4u;
                gradient[idx + 0] = static_cast<uint8_t>((x * 255u) / (W - 1u));
                gradient[idx + 1] = static_cast<uint8_t>((y * 255u) / (H - 1u));
                gradient[idx + 2] = static_cast<uint8_t>(255u - (x * 200u) / (W - 1u));
                gradient[idx + 3] = 255u;
            }
        }
        upload_rgba8_texture(1, "tex_gradient", W, H, gradient);
        CHECK_NE(tex_table.register_texture(TEX_GRADIENT_GUID, proc_views[1].handle), MaterialTextureTable::INVALID_TEXTURE_INDEX);

        // 3. Metallic (B) + Roughness (G) alternating vertical stripes
        Vector<uint8_t> mr_stripes(W * H * 4u);
        for (uint y = 0; y < H; ++y) {
            for (uint x = 0; x < W; ++x) {
                bool glossy         = ((x / 8u) & 1u) == 0u;
                uint idx            = (y * W + x) * 4u;
                mr_stripes[idx + 0] = 255u;
                mr_stripes[idx + 1] = glossy ? 28u : 230u; // G = roughness
                mr_stripes[idx + 2] = glossy ? 255u : 15u; // B = metallic
                mr_stripes[idx + 3] = 255u;
            }
        }
        upload_rgba8_texture(2, "tex_mr_stripes", W, H, mr_stripes);
        CHECK_NE(tex_table.register_texture(TEX_MR_STRIP_GUID, proc_views[2].handle), MaterialTextureTable::INVALID_TEXTURE_INDEX);
    }

    void setup_scene()
    {
        // Validate Standard.matshader to get reflected Params layout including TextureHandle slots
        MaterialValidationOptions vopts{};
        vopts.fs_loader = loader;
        vopts.compiler  = compiler.get();

        MaterialShaderAsset standard_shader{};
        Path                std_path = Path(LYRA_SOURCE_DIR) / "Engine" / "Assets" / "Shading" / "Standard.matshader";
        auto                vres     = MaterialShaderAsset::validate_file(std_path, vopts, &standard_shader);
        REQUIRE(vres.ok());

        // 1. Camera framing 4 textured spheres in a row
        auto  cam_entity = ecs_world.create("MainCamera");
        auto& cam        = ecs_world.add_component<Camera>(cam_entity);
        cam.fov          = 40.0f;
        cam.aspect       = float(desc.width) / float(desc.height);
        cam.near_plane   = 0.1f;
        cam.far_plane    = 100.0f;
        cam.projection   = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

        auto& cam_xform    = ecs_world.add_component<TransformLocal>(cam_entity);
        cam_xform.position = Vector3(0.0f, 0.5f, 5.2f);
        cam_xform.rotation = glm::quatLookAt(glm::normalize(Vector3(0.0f, 0.0f, 0.0f) - cam_xform.position), Vector3(0.0f, 1.0f, 0.0f));

        // 2. Directional Sun Light
        auto  sun_entity   = ecs_world.create("Sun");
        auto& dir          = ecs_world.add_component<DirectionalLight>(sun_entity);
        dir.direction      = glm::normalize(Vector3(0.5f, -0.7f, -0.6f));
        dir.color          = Vector3(1.0f, 0.98f, 0.95f);
        dir.intensity      = 25000.0f;
        auto& sun          = ecs_world.add_component<Sun>(sun_entity);
        sun.angular_radius = 0.005f;

        // 3. Neutral ground plane
        auto  ground_entity   = ecs_world.create("Ground");
        auto& ground_mesh     = ecs_world.add_component<Mesh>(ground_entity);
        ground_mesh.mesh      = MeshAssetHandle(PROCEDURAL_PLANE_GUID);
        ground_mesh.material  = MaterialAssetHandle(PROCEDURAL_MATERIAL_GROUND_GUID);
        auto& ground_xform    = ecs_world.add_component<TransformLocal>(ground_entity);
        ground_xform.position = Vector3(0.0f, -0.8f, 0.0f);
        ground_xform.scale    = Vector3(10.0f);

        // 4. Four textured spheres exercising bindless base_color_tex & metallic_roughness_tex
        const float x_positions[4] = {-2.1f, -0.7f, 0.7f, 2.1f};
        for (uint i = 0; i < 4; ++i) {
            AssetID       mat_guid = 0x7E57000000000000ULL + i;
            MaterialAsset mat{};
            mat.shader_id        = "lyra:Standard";
            mat.shading_model_id = BuiltinShadingModels::STANDARD;

            if (i == 0) {
                mat.set("base_color", Vector4(1.0f, 1.0f, 1.0f, 1.0f));
                mat.set("metallic", 0.0f);
                mat.set("roughness", 0.45f);
                mat.set("occlusion", 1.0f);
                mat.set_texture("base_color_tex", TextureAssetHandle(TEX_CHECKER_GUID));
            } else if (i == 1) {
                mat.set("base_color", Vector4(1.0f, 1.0f, 1.0f, 1.0f));
                mat.set("metallic", 0.0f);
                mat.set("roughness", 0.35f);
                mat.set("occlusion", 1.0f);
                mat.set_texture("base_color_tex", TextureAssetHandle(TEX_GRADIENT_GUID));
            } else if (i == 2) {
                mat.set("base_color", Vector4(1.0f, 0.78f, 0.34f, 1.0f));
                mat.set("metallic", 1.0f);
                mat.set("roughness", 1.0f);
                mat.set("occlusion", 1.0f);
                mat.set_texture("metallic_roughness_tex", TextureAssetHandle(TEX_MR_STRIP_GUID));
            } else {
                mat.set("base_color", Vector4(1.0f, 1.0f, 1.0f, 1.0f));
                mat.set("metallic", 1.0f);
                mat.set("roughness", 1.0f);
                mat.set("occlusion", 1.0f);
                mat.set_texture("base_color_tex", TextureAssetHandle(TEX_CHECKER_GUID));
                mat.set_texture("metallic_roughness_tex", TextureAssetHandle(TEX_MR_STRIP_GUID));
            }

            render_world->register_material(mat_guid, mat);
            packed_material_bytes[mat_guid] = MaterialShaderCompiler::pack_params(mat, standard_shader, &tex_table);

            auto  entity   = ecs_world.create("TexturedSphere_" + std::to_string(i));
            auto& mesh     = ecs_world.add_component<Mesh>(entity);
            mesh.mesh      = MeshAssetHandle(PROCEDURAL_SPHERE_GUID);
            mesh.material  = MaterialAssetHandle(mat_guid);
            auto& xform    = ecs_world.add_component<TransformLocal>(entity);
            xform.position = Vector3(x_positions[i], 0.0f, 0.0f);
            xform.scale    = Vector3(0.55f);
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
        caps.features               = RendererFeature::RASTERIZATION | RendererFeature::POST_PROCESSING | RendererFeature::DEBUG_VISUALIZATION;
        caps.supported_primitives   = PrimitiveSupport::MESH;
        caps.max_directional_lights = 4;
        caps.max_local_lights       = 4096;
        caps.max_samples_per_pixel  = 1;
        caps.supports_hdr           = true;
        render_world->extract(ecs_world, caps);

        FrameGraphBuilder builder;

        FrameGraphTexture backbuffer_tex{};
        backbuffer_tex.texture = backbuffer.texture;
        backbuffer_tex.view    = backbuffer.view;
        backbuffer_tex.format  = get_backbuffer_format();
        backbuffer_tex.state   = undefined_texture_state();
        auto color_target      = builder.import(backbuffer_tex);

        struct DepthPassData
        {
            FrameGraphHandle<FrameGraphTexture> depth;
        };
        auto depth_alloc = builder.add_pass<DepthPassData>(
            "DepthAllocPass",
            [&](DepthPassData& data, FrameGraphPassBuilder& pass_builder) {
                auto depth_desc   = GPUTextureDescriptor{};
                depth_desc.label  = "textured_materials_depth_buffer";
                depth_desc.size   = {desc.width, desc.height, 1};
                depth_desc.format = GPUTextureFormat::DEPTH32FLOAT;
                depth_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.depth        = pass_builder.create<FrameGraphTexture>(depth_desc);
            },
            [](const DepthPassData&, FrameGraphResources&, FrameGraphContext*) {
            });
        auto depth_target = depth_alloc.depth;

        RenderView view    = render_world->get_view();
        view.render_extent = {desc.width, desc.height};

        ViewUniforms view_uniforms;
        view_uniforms.init(view, arena);

        RenderScene scene = render_world->get_scene();

        // Bind global bindless material texture table and attach pre-packed per-material Params
        scene.material_textures_table = tex_table.get_resource_table();
        for (auto& mesh : scene.meshes) {
            if (auto it = packed_material_bytes.find(mesh.material.guid); it != packed_material_bytes.end()) {
                mesh.packed_params = it->second;
            }
        }

        FrameGraphHandle<FrameGraphTexture> shadow_map_h{};
        if (!scene.directional_lights.empty() && shadow_pass.valid()) {
            auto s_data  = shadow_pass.add(builder, view, scene);
            shadow_map_h = s_data.shadow_map_array;
        }

        auto           culling_data = light_culling_pass.add(builder, view, scene, {});
        GPUBufferSlice lights_slice = light_culling_pass.get_lights_slice();

        struct HDRAllocData
        {
            FrameGraphHandle<FrameGraphTexture> color;
        };
        auto hdr_alloc = builder.add_pass<HDRAllocData>(
            "HDRAllocPass",
            [&](HDRAllocData& data, FrameGraphPassBuilder& pass_builder) {
                auto hdr_desc   = GPUTextureDescriptor{};
                hdr_desc.label  = "textured_materials_hdr_color";
                hdr_desc.size   = {desc.width, desc.height, 1};
                hdr_desc.format = GPUTextureFormat::RGBA16FLOAT;
                hdr_desc.usage  = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.color      = pass_builder.create<FrameGraphTexture>(hdr_desc);
            },
            [](const HDRAllocData&, FrameGraphResources&, FrameGraphContext*) {
            });

        auto sky_data      = skybox_pass.add(builder, hdr_alloc.color, depth_target, view, scene, GPULoadOp::CLEAR, GPULoadOp::CLEAR);
        auto current_color = sky_data.color_output;

        ForwardPassParams params{
            .color_target         = current_color,
            .depth_target         = depth_target,
            .shadow_map           = shadow_map_h,
            .cluster_grid_buffer  = culling_data.cluster_grid_buffer,
            .light_index_list     = culling_data.light_index_list,
            .lights_slice         = lights_slice,
            .cluster_grid_x       = culling_data.cluster_grid_x,
            .cluster_grid_y       = culling_data.cluster_grid_y,
            .cluster_grid_z       = culling_data.cluster_grid_z,
            .num_lights           = static_cast<uint>(scene.directional_lights.size() + scene.local_lights.size()),
            .light_view_proj      = shadow_pass.get_light_view_proj(),
            .view                 = view,
            .scene                = scene,
            .extent               = {desc.width, desc.height},
            .color_format         = GPUTextureFormat::RGBA16FLOAT,
            .depth_format         = GPUTextureFormat::DEPTH32FLOAT,
            .depth_prepass_active = false,
            .color_load_op        = GPULoadOp::LOAD,
            .depth_load_op        = GPULoadOp::LOAD,
        };
        auto                fp_data = forward_pass.add(builder, params);
        TonemappingSettings tm_settings{};
        tm_settings.exposure = 0.45f;
        auto tm_data         = tonemap_pass.add(builder, fp_data.color_target, {desc.width, desc.height}, {}, tm_settings, get_backbuffer_format(), color_target);
        auto final_color     = tm_data.ldr_output;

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
        auto fg_ctx = FrameGraphContext{device, swp, command, &arena, &view_uniforms};
        graph->execute(&fg_ctx, &fg_allocator);
        command.submit();
    }
};

#ifdef LYRA_VULKAN_SUPPORT
TEST_CASE("rhi::vulkan::textured_materials" * doctest::description("Textured PBR spheres verifying bindless MaterialTextureTable sampling"))
{
    TestAppDescriptor desc{};
    desc.name          = "vulkan";
    desc.window        = false;
    desc.backend       = RHIBackend::VULKAN;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TexturedMaterialsApp(desc).run();
}
#endif

#ifdef WIN32
TEST_CASE("rhi::d3d12::textured_materials" * doctest::description("Textured PBR spheres verifying bindless MaterialTextureTable sampling"))
{
    TestAppDescriptor desc{};
    desc.name          = "d3d12";
    desc.window        = false;
    desc.backend       = RHIBackend::D3D12;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TexturedMaterialsApp(desc).run();
}
#endif

#ifdef __APPLE__
TEST_CASE("rhi::metal::textured_materials" * doctest::description("Textured PBR spheres verifying bindless MaterialTextureTable sampling"))
{
    TestAppDescriptor desc{};
    desc.name          = "metal";
    desc.window        = false;
    desc.backend       = RHIBackend::METAL;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    desc.compile_flags = CompileFlag::DEBUG;
    TexturedMaterialsApp(desc).run();
}
#endif

TEST_CASE("rhi::softgpu::textured_materials" * doctest::description("Textured PBR spheres verifying bindless MaterialTextureTable sampling"))
{
    TestAppDescriptor desc{};
    desc.name          = "softgpu";
    desc.window        = false;
    desc.backend       = RHIBackend::SOFTGPU;
    desc.width         = 640;
    desc.height        = 480;
    desc.rhi_flags     = RHIFlag::DEBUG;
    desc.compile_flags = CompileFlag::DEBUG;
    TexturedMaterialsApp(desc).run();
}
