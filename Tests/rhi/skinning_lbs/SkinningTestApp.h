#pragma once

#include <cmath>
#include <cstring>

#include "helper.h"
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/RenderWorld.h>
#include <Lyra/Rendering/ProceduralMesh.h>
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Rendering/Passes/SkinningPass.h>
#include <Lyra/Scene/AnimationSystem.h>
#include <Lyra/Components/Camera.h>
#include <Lyra/Components/Light.h>
#include <Lyra/Components/Mesh.h>
#include <Lyra/Components/SkinnedMesh.h>
#include <Lyra/Components/Transform.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>

namespace lyra::skinning_test
{
    inline MeshAsset build_skinned_cylinder(uint radial_segments, uint height_rings, float radius, float height)
    {
        MeshAsset mesh;
        MeshLOD&  lod = mesh.lods.emplace_back();

        Vector<Vector3> positions;
        Vector<Vector3> normals;
        Vector<Vector4> tangents;
        Vector<Vector2> uvs;
        Vector<ushort>  joints0;
        Vector<float>   weights0;
        Vector<uint>    indices;

        const float half_h = height * 0.5f;
        for (uint r = 0; r <= height_rings; ++r) {
            float v = static_cast<float>(r) / static_cast<float>(height_rings);
            float y = -half_h + v * height;

            float t  = std::clamp((v - 0.35f) / 0.30f, 0.0f, 1.0f);
            float w1 = t * t * (3.0f - 2.0f * t);
            float w0 = 1.0f - w1;

            for (uint s = 0; s <= radial_segments; ++s) {
                float u     = static_cast<float>(s) / static_cast<float>(radial_segments);
                float theta = u * 2.0f * glm::pi<float>();
                float cx    = std::cos(theta);
                float sz    = std::sin(theta);

                positions.emplace_back(cx * radius, y, sz * radius);
                normals.emplace_back(cx, 0.0f, sz);
                tangents.emplace_back(-sz, 0.0f, cx, 1.0f);
                uvs.emplace_back(u, v);

                joints0.push_back(0);
                joints0.push_back(1);
                joints0.push_back(0);
                joints0.push_back(0);

                weights0.push_back(w0);
                weights0.push_back(w1);
                weights0.push_back(0.0f);
                weights0.push_back(0.0f);
            }
        }

        const uint stride = radial_segments + 1;
        for (uint r = 0; r < height_rings; ++r) {
            for (uint s = 0; s < radial_segments; ++s) {
                uint i0 = r * stride + s;
                uint i1 = i0 + 1;
                uint i2 = (r + 1) * stride + s;
                uint i3 = i2 + 1;
                indices.push_back(i0);
                indices.push_back(i2);
                indices.push_back(i1);
                indices.push_back(i1);
                indices.push_back(i2);
                indices.push_back(i3);
            }
        }

        auto add_attr = [&](MeshSemantics sem, GPUVertexFormat fmt, uint count, const void* src, usize bytes) {
            MeshAttribute attr{};
            attr.semantics     = sem;
            attr.format        = fmt;
            attr.element_count = count;
            attr.data.resize(bytes);
            std::memcpy(attr.data.data(), src, bytes);
            lod.attributes.push_back(std::move(attr));
        };

        const uint vcount = static_cast<uint>(positions.size());
        add_attr(MeshSemantics::POSITION, GPUVertexFormat::FLOAT32x3, vcount, positions.data(), positions.size() * sizeof(Vector3));
        add_attr(MeshSemantics::NORMAL, GPUVertexFormat::FLOAT32x3, vcount, normals.data(), normals.size() * sizeof(Vector3));
        add_attr(MeshSemantics::TANGENT, GPUVertexFormat::FLOAT32x4, vcount, tangents.data(), tangents.size() * sizeof(Vector4));
        add_attr(MeshSemantics::TEXCOORD0, GPUVertexFormat::FLOAT32x2, vcount, uvs.data(), uvs.size() * sizeof(Vector2));
        add_attr(MeshSemantics::JOINTS0, GPUVertexFormat::UINT16x4, vcount, joints0.data(), joints0.size() * sizeof(ushort));
        add_attr(MeshSemantics::WEIGHTS0, GPUVertexFormat::FLOAT32x4, vcount, weights0.data(), weights0.size() * sizeof(float));

        IndexedTopology topo{};
        topo.index_format = GPUIndexFormat::UINT32;
        topo.index_data.resize(indices.size() * sizeof(uint));
        std::memcpy(topo.index_data.data(), indices.data(), topo.index_data.size());
        lod.topology = std::move(topo);

        mesh.min_bounds = Vector3(-radius * 3.0f, -half_h, -radius * 3.0f);
        mesh.max_bounds = Vector3(radius * 3.0f, half_h, radius * 3.0f);
        return mesh;
    }

    inline SkeletonAsset build_two_bone_skeleton()
    {
        SkeletonAsset skel;

        Bone root{};
        root.name                = "root";
        root.parent              = -1;
        root.bind_translation    = Vector3(0.0f, -2.0f, 0.0f);
        root.inverse_bind_matrix = glm::translate(Matrix4x4(1.0f), Vector3(0.0f, 2.0f, 0.0f));
        skel.bones.push_back(root);

        Bone upper{};
        upper.name                = "upper";
        upper.parent              = 0;
        upper.bind_translation    = Vector3(0.0f, 2.0f, 0.0f);
        upper.inverse_bind_matrix = Matrix4x4(1.0f);
        skel.bones.push_back(upper);

        return skel;
    }

    inline AnimationClipAsset build_bend_animation()
    {
        AnimationClipAsset clip;
        clip.clip_name = "bend";
        clip.duration  = 1.0f;

        AnimationChannel ch;
        ch.target_bone            = "upper";
        ch.rotation.interpolation = AnimationInterpolation::LINEAR;
        ch.rotation.times         = {0.0f, 1.0f};
        ch.rotation.values        = {
            Quaternion(1.0f, 0.0f, 0.0f, 0.0f),
            glm::angleAxis(glm::radians(-65.0f), Vector3(0.0f, 0.0f, 1.0f)),
        };
        clip.channels.push_back(std::move(ch));
        return clip;
    }

    struct SkinningTestApp : public TestApp
    {
        RendererPlugin        plugin;
        RendererHandle        renderer_handle;
        ResourceRetire        retire;
        Own<GeometryCache>    geo_cache;
        SkinningPass          skinning_pass;
        Own<RenderWorld>      render_world;
        World                 ecs_world;
        FrameGraph::Allocator fg_allocator{&resource_retire};
        FrameArena            arena;
        SkinningMode          mode;

        MeshAssetHandle     skinned_mesh_handle = MeshAssetHandle(0x534B494E00000001ULL);
        MaterialAssetHandle bar_mat_handle      = MaterialAssetHandle(0x534B494E00000002ULL);
        MaterialAssetHandle floor_mat_handle    = MaterialAssetHandle(0x534B494E00000003ULL);

        SkinningTestApp(const TestAppDescriptor& desc, SkinningMode in_mode) : TestApp(desc), mode(in_mode)
        {
            auto& device = RHI::get_current_device();

            REQUIRE(plugin.load("lyra-forward"));
            auto api = plugin.get_api();
            REQUIRE(api != nullptr);

            RendererDescriptor rdesc{};
            rdesc.device          = device;
            rdesc.compiler        = *compiler;
            rdesc.shader_cache    = cache.get();
            rdesc.file_loader     = loader;
            rdesc.initial_extent  = {desc.width, desc.height};
            rdesc.system_textures = &system_textures;
            rdesc.system_samplers = &system_samplers;
            rdesc.system_textures = &system_textures;
            rdesc.color_format    = get_backbuffer_format();
            rdesc.depth_format    = GPUTextureFormat::DEPTH32FLOAT;
            REQUIRE(api->create_renderer(renderer_handle, rdesc));
            REQUIRE(renderer_handle.valid());

            api->configure(renderer_handle, toml::parse(R"(
                enable_shadows = true
                exposure = 1.0
            )"));

            retire.init(3);
            arena.init(device);

            geo_cache = make_own<GeometryCache>(retire);
            init_procedural_meshes(*geo_cache);

            MeshAsset cyl_mesh = build_skinned_cylinder(12, 16, 0.45f, 4.0f);
            geo_cache->acquire(skinned_mesh_handle, cyl_mesh, GeometryForm::INDEXED);

            REQUIRE(skinning_pass.init({.device = device, .compiler = *compiler, .shader_cache = cache.get(), .file_loader = loader}, {.retire = &retire}));

            render_world = make_own<RenderWorld>(*geo_cache);
            render_world->set_skinning_pass(&skinning_pass);

            MaterialAsset bar_mat{};
            bar_mat.shader_id         = "lyra:Standard";
            bar_mat.base_color_factor = Vector4(0.85f, 0.35f, 0.22f, 1.0f);
            bar_mat.roughness_factor  = 0.35f;
            bar_mat.metallic_factor   = 0.15f;
            render_world->register_material(bar_mat_handle, bar_mat);

            MaterialAsset floor_mat{};
            floor_mat.shader_id         = "lyra:Standard";
            floor_mat.base_color_factor = Vector4(0.45f, 0.48f, 0.52f, 1.0f);
            floor_mat.roughness_factor  = 0.8f;
            render_world->register_material(floor_mat_handle, floor_mat);

            setup_scene();
        }

        ~SkinningTestApp() override
        {
            auto& device = RHI::get_current_device();
            device.wait();
            arena.destroy();
            skinning_pass.destroy();
            if (renderer_handle.valid()) {
                plugin.get_api()->delete_renderer(renderer_handle);
            }
        }

        void setup_scene()
        {
            auto   cam_node = ecs_world.create("camera");
            Camera cam{};
            cam.fov        = 45.0f;
            cam.aspect     = static_cast<float>(desc.width) / static_cast<float>(desc.height);
            cam.near_plane = 0.1f;
            cam.far_plane  = 100.0f;
            ecs_world.add_component<Camera>(cam_node, cam);
            TransformLocal cam_tf{};
            cam_tf.position = Vector3(0.0f, 0.8f, 7.2f);
            cam_tf.rotation = glm::quatLookAt(glm::normalize(Vector3(0.6f, 0.1f, 0.0f) - cam_tf.position), Vector3(0.0f, 1.0f, 0.0f));
            ecs_world.add_component<TransformLocal>(cam_node, cam_tf);

            auto             light_node = ecs_world.create("sun");
            DirectionalLight light{};
            light.direction = glm::normalize(Vector3(0.4f, -0.7f, -0.5f));
            light.color     = Vector3(1.0f, 0.96f, 0.9f);
            light.intensity = 50000.0f;
            ecs_world.add_component<DirectionalLight>(light_node, light);

            auto floor_node = ecs_world.create("floor");
            ecs_world.add_component<Mesh>(floor_node, Mesh{.mesh = MeshAssetHandle(PROCEDURAL_PLANE_GUID), .material = floor_mat_handle});
            ecs_world.add_component<TransformLocal>(floor_node,
                TransformLocal{
                    .position = Vector3(0.0f, -2.1f, 0.0f),
                    .scale    = Vector3(3.0f, 1.0f, 3.0f),
                });

            SkeletonAsset      skel = build_two_bone_skeleton();
            AnimationClipAsset clip = build_bend_animation();

            SkinnedMesh skinned{};
            skinned.mesh     = skinned_mesh_handle;
            skinned.material = bar_mat_handle;
            skinned.mode     = mode;
            skinned.bone_matrices.resize(skel.bones.size(), Matrix4x4(1.0f));
            evaluate_animation_clip(skel, clip, 1.0f, Span<Matrix4x4>(skinned.bone_matrices));

            auto bar_node = ecs_world.create("skinned_bar");
            ecs_world.add_component<SkinnedMesh>(bar_node, std::move(skinned));
            ecs_world.add_component<TransformLocal>(bar_node,
                TransformLocal{
                    .position = Vector3(0.0f, 0.0f, 0.0f),
                });
        }

        void render(const GPUSurfaceTexture& backbuffer) override
        {
            auto& device = RHI::get_current_device();
            auto  api    = plugin.get_api();

            auto command = execute([&]() {
                auto cmd_desc  = GPUCommandBufferDescriptor{};
                cmd_desc.queue = GPUQueueType::DEFAULT;
                return device.create_command_buffer(cmd_desc);
            });

            if (desc.window) {
                command.wait(backbuffer.available, GPUBarrierSync::PIXEL_SHADING);
                command.signal(backbuffer.complete, GPUBarrierSync::RENDER_TARGET);
            }

            for (auto [entity] : ecs_world.registry.storage<Entity>().each()) {
                if (auto tl = ecs_world.registry.try_get<TransformLocal>(entity)) {
                    Matrix4x4 t = glm::translate(Matrix4x4(1.0f), tl->position);
                    Matrix4x4 r = glm::mat4_cast(tl->rotation);
                    Matrix4x4 s = glm::scale(Matrix4x4(1.0f), tl->scale);
                    ecs_world.add_component<TransformWorld>(entity, TransformWorld{.xform = t * r * s});
                }
            }

            auto  view_entity = ecs_world.registry.view<Camera>().front();
            auto& cam         = ecs_world.registry.get<Camera>(view_entity);
            cam.projection    = glm::perspective(glm::radians(cam.fov), cam.aspect, cam.near_plane, cam.far_plane);

            render_world->extract(ecs_world, api->get_capabilities());

            retire.tick();
            arena.tick();

            if (!render_world->get_skinning_jobs().empty()) {
                skinning_pass.execute(command, render_world->get_skinning_jobs(), arena);
            }

            auto& scene             = render_world->get_scene();
            scene.clear_color       = Vector4(0.12f, 0.14f, 0.18f, 1.0f);
            scene.ambient_color     = Vector3(0.15f, 0.17f, 0.22f);
            scene.ambient_intensity = 1.0f;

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
} // namespace lyra::skinning_test
