#include <glm/gtc/epsilon.hpp>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/MotionVectorPass.h>

using namespace lyra;
using namespace lyra;

static bool matrices_differ(const Matrix4x4& a, const Matrix4x4& b)
{
    for (int c = 0; c < 4; ++c) {
        if (glm::any(glm::epsilonNotEqual(a[c], b[c], 1e-6f))) {
            return true;
        }
    }
    return false;
}

static bool has_dynamic_meshes(const RenderScene& scene, View<uint> visible_mesh_indices, bool has_visibility)
{
    const usize count = has_visibility ? visible_mesh_indices.size() : scene.meshes.size();
    for (usize i = 0; i < count; ++i) {
        const uint mesh_idx = has_visibility ? visible_mesh_indices[i] : static_cast<uint>(i);
        if (mesh_idx >= static_cast<uint>(scene.meshes.size())) {
            continue;
        }
        const auto& mesh = scene.meshes[mesh_idx];
        if (matrices_differ(mesh.transform, mesh.prev_transform)) {
            return true;
        }
    }
    return false;
}

bool MotionVectorPass::init(
    GPUDevice        dev,
    Compiler         compiler,
    GPUTextureFormat depth_format,
    ShaderCache*     shader_cache,
    FileLoader*      file_loader)
{
    if (valid()) {
        if (cached_depth_format == depth_format) {
            return true;
        }
        destroy();
    }

    device              = dev;
    cached_depth_format = depth_format;

    PipelineShaderDescriptor cam_desc{};
    cam_desc.module        = "sys://Shaders/PostProcess/MotionVectors.slang";
    cam_desc.compute_entry = "cs_camera_motion";

    auto cam_res = ComputePipelineBuilder(device, compiler, file_loader)
                       .with_shader_cache(shader_cache)
                       .with_shader(cam_desc)
                       .with_label("camera_motion_vectors_pipeline")
                       .build();
    if (!cam_res) {
        spdlog::error("{}", cam_res.error());
        return false;
    }
    camera_pipeline = std::move(*cam_res);

    auto obj_desc           = PipelineShaderDescriptor{};
    obj_desc.module         = "sys://Shaders/PostProcess/MotionVectors.slang";
    obj_desc.vertex_entry   = "vs_object_motion";
    obj_desc.fragment_entry = "fs_object_motion";

    auto pos_attr            = GPUVertexAttribute{};
    pos_attr.format          = GPUVertexFormat::FLOAT32x3;
    pos_attr.offset          = 0;
    pos_attr.shader_location = 0;
    pos_attr.shader_semantic = "POSITION";

    Vector<GPUVertexAttribute> pos_attribs{pos_attr};
    auto                       pos_layout = GPUVertexBufferLayout{};
    pos_layout.array_stride               = sizeof(Vector3);
    pos_layout.step_mode                  = GPUVertexStepMode::VERTEX;
    pos_layout.attributes                 = pos_attribs;

    Vector<GPUVertexBufferLayout> vlayouts{pos_layout};
    Vector<GPUColorTargetState>   rstates(1);
    rstates[0].format       = GPUTextureFormat::RG16FLOAT;
    rstates[0].blend_enable = false;

    auto obj_res = RenderPipelineBuilder(device, compiler, file_loader)
                       .with_shader_cache(shader_cache)
                       .with_shader(obj_desc)
                       .with_vertex_layouts(vlayouts)
                       .with_targets(rstates)
                       .with_depth_stencil(cached_depth_format, false, GPUCompareFunction::LESS_EQUAL)
                       .with_cull_mode(GPUCullMode::BACK)
                       .with_label("object_motion_vectors_pipeline")
                       .build();
    if (!obj_res) {
        spdlog::error("{}", obj_res.error());
        return false;
    }
    object_pipeline = std::move(*obj_res);

    return valid();
}

void MotionVectorPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    object_pipeline.destroy();
    camera_pipeline.destroy();
    device = {};
}

MotionVectorData MotionVectorPass::add_camera_motion_pass(
    FrameGraphBuilder&                  builder,
    const RenderView&                   view,
    FrameGraphHandle<FrameGraphTexture> depth_buffer,
    GPUExtent2D                         extent)
{
    return builder.add_pass<MotionVectorData>(
        "CameraMotionVectors",
        [depth_buffer, extent](MotionVectorData& data, FrameGraphPassBuilder& pass_builder) {
            data.depth_input = pass_builder.sample(depth_buffer);

            auto mv_desc        = GPUTextureDescriptor{};
            mv_desc.label       = "scene_motion_vectors";
            mv_desc.size        = {extent.width, extent.height, 1};
            mv_desc.format      = GPUTextureFormat::RG16FLOAT;
            mv_desc.usage       = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            data.motion_vectors = pass_builder.create<FrameGraphTexture>(mv_desc);
        },
        [this, view, extent](const MotionVectorData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }

            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_input);
            auto mv_tex    = resources.get<FrameGraphTexture>(data.motion_vectors);
            if (!depth_tex || !mv_tex) {
                return;
            }

            CameraMotionUniforms uniforms{};
            uniforms.unjittered_inv_view_proj = glm::inverse(view.unjittered_view_projection);
            uniforms.prev_view_proj           = view.prev_view_projection;
            uniforms.width                    = extent.width;
            uniforms.height                   = extent.height;
            auto uniform_slice                = ctx->create_uniform(uniforms);

            Array<GPUBindGroupEntry, 3> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = uniform_slice;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = depth_tex->view;

            entries[2].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = mv_tex->view;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = camera_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto cmd = ctx->cmdlist;
            cmd.set_pipeline(camera_pipeline);
            cmd.set_bind_group(0, bg);
            cmd.dispatch_workgroups((extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u);
        });
}

MotionVectorData MotionVectorPass::add_object_motion_pass(
    FrameGraphBuilder&                  builder,
    const RenderView&                   view,
    const RenderScene&                  scene,
    FrameGraphHandle<FrameGraphTexture> depth_buffer,
    FrameGraphHandle<FrameGraphTexture> motion_vectors,
    GPUExtent2D                         extent,
    View<uint>                          visible_mesh_indices,
    bool                                has_visibility)
{
    Vector<uint> visible_indices;
    if (has_visibility) {
        visible_indices.assign(visible_mesh_indices.begin(), visible_mesh_indices.end());
    }

    return builder.add_pass<MotionVectorData>(
        "ObjectMotionVectors",
        [depth_buffer, motion_vectors](MotionVectorData& data, FrameGraphPassBuilder& pass_builder) {
            data.depth_input    = pass_builder.render(depth_buffer);
            data.motion_vectors = pass_builder.render(motion_vectors);
        },
        [this, view, &scene, extent, has_visibility, visible_indices = std::move(visible_indices)](const MotionVectorData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }

            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_input);
            auto mv_tex    = resources.get<FrameGraphTexture>(data.motion_vectors);
            if (!depth_tex || !mv_tex) {
                return;
            }

            auto color_att     = GPURenderPassColorAttachment{};
            color_att.view     = mv_tex->view;
            color_att.load_op  = GPULoadOp::LOAD;
            color_att.store_op = GPUStoreOp::STORE;

            auto depth_att           = GPURenderPassDepthStencilAttachment{};
            depth_att.view           = depth_tex->view;
            depth_att.depth_load_op  = GPULoadOp::LOAD;
            depth_att.depth_store_op = GPUStoreOp::STORE;

            auto pass_desc                     = GPURenderPassDescriptor{};
            pass_desc.color_attachments        = color_att;
            pass_desc.depth_stencil_attachment = depth_att;

            auto cmd = ctx->cmdlist;
            cmd.begin_render_pass(pass_desc);
            cmd.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            cmd.set_scissor_rect(0, 0, extent.width, extent.height);
            cmd.set_pipeline(object_pipeline);

            const usize draw_count = has_visibility ? visible_indices.size() : scene.meshes.size();
            for (usize i = 0; i < draw_count; ++i) {
                const uint mesh_idx = has_visibility ? visible_indices[i] : static_cast<uint>(i);
                if (mesh_idx >= static_cast<uint>(scene.meshes.size())) {
                    continue;
                }
                const auto& mesh = scene.meshes[mesh_idx];
                if (!matrices_differ(mesh.transform, mesh.prev_transform)) {
                    continue;
                }
                if (!mesh.geometry.vertex_slice.valid() || !mesh.geometry.index_slice.valid() || mesh.index_count == 0) {
                    continue;
                }

                ObjectMotionUniforms obj_u{};
                obj_u.model                = mesh.transform;
                obj_u.prev_model           = mesh.prev_transform;
                obj_u.view_proj            = view.view_projection;
                obj_u.unjittered_view_proj = view.unjittered_view_projection;
                obj_u.prev_view_proj       = view.prev_view_projection;
                auto obj_slice             = ctx->create_uniform(obj_u);

                Array<GPUBindGroupEntry, 1> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 3;
                entries[0].buffer  = obj_slice;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = object_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                GPUBuffer vbuf{};
                vbuf.handle = mesh.geometry.vertex_slice.buffer;
                GPUBuffer ibuf{};
                ibuf.handle = mesh.geometry.index_slice.buffer;

                cmd.set_bind_group(0, bg);
                cmd.set_vertex_buffer(0, vbuf, mesh.geometry.vertex_slice.offset + mesh.geometry.stream_offsets.position);
                cmd.set_index_buffer(ibuf, mesh.geometry.index_format, mesh.geometry.index_slice.offset);
                cmd.draw_indexed(mesh.index_count, 1, mesh.first_index, 0, 0);
            }

            cmd.end_render_pass();
        });
}

MotionVectorData MotionVectorPass::add(
    FrameGraphBuilder&                  builder,
    const RenderView&                   view,
    const RenderScene&                  scene,
    FrameGraphHandle<FrameGraphTexture> depth_buffer,
    GPUExtent2D                         extent,
    View<uint>                          visible_mesh_indices,
    bool                                has_visibility)
{
    MotionVectorData result{};
    if (!valid() || !depth_buffer.valid() ||
        extent.width == 0 || extent.height == 0) {
        return result;
    }

    // 1. camera-only velocity for all pixels (sky + static geometry)
    result = add_camera_motion_pass(builder, view, depth_buffer, extent);

    // 2. overwrite dynamic object pixels (prev_transform != transform)
    if (object_pipeline.valid() && has_dynamic_meshes(scene, visible_mesh_indices, has_visibility)) {
        result = add_object_motion_pass(
            builder, view, scene, depth_buffer, result.motion_vectors, extent, visible_mesh_indices, has_visibility);
    }

    return result;
}
