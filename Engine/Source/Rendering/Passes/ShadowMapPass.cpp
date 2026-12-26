#include <Lyra/Utilities/Math.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/ShadowMapPass.h>

using namespace lyra;

struct PointShadowJob
{
    Vector3 position;
    float   range;
};

static Matrix4x4 compute_spot_view_proj(const RenderLight& light)
{
    Vector3 dir = glm::length(light.direction) > 1e-4f
                      ? glm::normalize(light.direction)
                      : Vector3(0.0f, -1.0f, 0.0f);
    Vector3 up  = std::abs(glm::dot(dir, Vector3(0.0f, 1.0f, 0.0f))) > 0.99f
                      ? Vector3(0.0f, 0.0f, 1.0f)
                      : Vector3(0.0f, 1.0f, 0.0f);

    float     fov       = std::clamp(light.spot_outer_angle * 2.0f, 0.05f, glm::radians(175.0f));
    float     far_plane = std::max(light.range, 0.2f);
    Matrix4x4 l_view    = glm::lookAt(light.position, light.position + dir, up);
    Matrix4x4 l_proj    = glm::perspective(fov, 1.0f, 0.05f, far_plane);
    return l_proj * l_view;
}

static Matrix4x4 compute_point_face_view_proj(const Vector3& pos, float range, uint face)
{
    // cubemap face targets & up vectors aligned with IBLCooker / Vulkan / Metal / D3D12 cubemap convention
    static constexpr Array<Vector3, 6> FACE_DIRS = {
        Vector3(1.0f, 0.0f, 0.0f),
        Vector3(-1.0f, 0.0f, 0.0f),
        Vector3(0.0f, 1.0f, 0.0f),
        Vector3(0.0f, -1.0f, 0.0f),
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, -1.0f),
    };
    static constexpr Array<Vector3, 6> FACE_UPS = {
        Vector3(0.0f, -1.0f, 0.0f),
        Vector3(0.0f, -1.0f, 0.0f),
        Vector3(0.0f, 0.0f, 1.0f),
        Vector3(0.0f, 0.0f, -1.0f),
        Vector3(0.0f, -1.0f, 0.0f),
        Vector3(0.0f, -1.0f, 0.0f),
    };

    float     far_plane = std::max(range, 0.2f);
    Matrix4x4 l_view    = glm::lookAt(pos, pos + FACE_DIRS[face], FACE_UPS[face]);
    Matrix4x4 l_proj    = glm::perspective(glm::half_pi<float>(), 1.0f, 0.05f, far_plane);
    l_proj[1][1] *= -1.0f;
    return l_proj * l_view;
}

static void destroy_view_list(Vector<GPUTextureView>& views, GPUTextureView& aggregate_view)
{
    for (auto& v : views) {
        if (v.valid()) {
            v.destroy();
        }
    }
    views.clear();
    if (aggregate_view.valid()) {
        aggregate_view.destroy();
    }
}

template <typename CascadeDataT, typename InstanceDataT>
static void render_shadow_pass_for_view(
    GPUCommandBuffer&                  command,
    GPUTextureViewHandle               color_view,
    GPUTextureViewHandle               depth_view,
    uint                               resolution,
    const RenderPipelineBundle&        active_pipeline,
    const Ref<GeometryBindGroupCache>& geometry_cache,
    const CascadeDataT&                cascade_data,
    const RenderScene&                 scene,
    View<uint>                         shadow_mesh_indices,
    bool                               has_visibility,
    FrameGraphContext*                 ctx)
{
    Array<GPURenderPassColorAttachment, 1> color_attachments{};
    if (color_view.valid()) {
        color_attachments[0].view        = color_view;
        color_attachments[0].clear_value = GPUColor{1.0f, 1.0f, 1.0f, 1.0f};
        color_attachments[0].load_op     = GPULoadOp::CLEAR;
        color_attachments[0].store_op    = GPUStoreOp::STORE;
    }

    auto depth_attachment              = GPURenderPassDepthStencilAttachment{};
    depth_attachment.view              = depth_view;
    depth_attachment.depth_clear_value = 1.0f;
    depth_attachment.depth_load_op     = GPULoadOp::CLEAR;
    depth_attachment.depth_store_op    = GPUStoreOp::STORE;

    auto desc = GPURenderPassDescriptor{};
    if (color_view.valid()) {
        desc.color_attachments = color_attachments;
    }
    desc.depth_stencil_attachment = depth_attachment;

    command.begin_render_pass(desc);
    command.set_viewport(0.0f, 0.0f, static_cast<float>(resolution), static_cast<float>(resolution));
    command.set_scissor_rect(0, 0, resolution, resolution);
    command.set_pipeline(active_pipeline);

    const auto& blayouts = active_pipeline.layout.bind_group_layouts;
    if (!blayouts.empty()) {
        auto u_slice = ctx->create_uniform(cascade_data);

        Array<GPUBindGroupEntry, 1> entries{};
        entries[0].type    = GPUResourceType::BUFFER;
        entries[0].binding = 0;
        entries[0].buffer  = u_slice;

        auto bg_desc    = GPUBindGroupDescriptor{};
        bg_desc.layout  = blayouts[0];
        bg_desc.entries = entries;
        auto bg         = ctx->allocate(bg_desc);
        if (bg.valid()) {
            command.set_bind_group(0, bg);
        }
    }

    ulong last_bound_vbuf = ~0ull;

    const usize draw_count = has_visibility ? shadow_mesh_indices.size() : scene.meshes.size();
    for (usize i = 0; i < draw_count; ++i) {
        const uint mesh_idx = has_visibility ? shadow_mesh_indices[i] : static_cast<uint>(i);
        if (mesh_idx >= static_cast<uint>(scene.meshes.size())) {
            continue;
        }
        const auto& mesh = scene.meshes[mesh_idx];
        if (!mesh.cast_shadows || !mesh.geometry.valid() || mesh.index_count == 0) {
            continue;
        }

        GPUBufferHandle vb_handle = mesh.geometry.vertex_slice.buffer;
        if (!vb_handle.valid()) {
            continue;
        }

        if (blayouts.size() > 1) {
            auto bg = mesh.geometry.vertex_bind_group;
            if (!bg.valid() && geometry_cache) {
                bg = geometry_cache->get_or_create(vb_handle);
            }

            if (bg.valid() && last_bound_vbuf != vb_handle.value) {
                command.set_bind_group(1, bg);
                last_bound_vbuf = vb_handle.value;
            }
        }

        const auto& offsets     = mesh.geometry.stream_offsets;
        GPUSize64   base_offset = mesh.geometry.vertex_slice.offset;

        InstanceDataT inst{};
        inst.model           = mesh.transform;
        inst.position_offset = static_cast<uint>(base_offset + (offsets.has_position() ? offsets.position : 0));

        command.set_immediates(0, inst);

        GPUBuffer ibuf{};
        ibuf.handle = mesh.geometry.index_slice.buffer;

        command.set_index_buffer(ibuf, mesh.geometry.index_format, mesh.geometry.index_slice.offset);
        command.draw_indexed(mesh.index_count, 1, mesh.first_index, 0, 0);
    }

    command.end_render_pass();
}

bool ShadowMapPass::init(const RenderInitContext& ctx, const ShadowMapPassDesc& desc)
{
    if (valid()) {
        if (cached_depth_format == desc.depth_format) {
            return true;
        }
        destroy();
    }

    device              = ctx.device;
    cached_depth_format = desc.depth_format;

    // 1. compile and reflect directional/spot depth pipeline from sys://Shaders/Forward/ShadowDepth.slang
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module         = (desc.shaders_root / "Forward/ShadowDepth.slang").string();
    shader_desc.vertex_entry   = "vsmain";
    shader_desc.fragment_entry = "fsmain";

    GPUDepthStencilState ds{};
    ds.depth_compare          = GPUCompareFunction::LESS_EQUAL;
    ds.depth_write_enabled    = true;
    ds.format                 = cached_depth_format;
    ds.depth_bias             = 2;
    ds.depth_bias_slope_scale = 1.75f;

    auto pipeline_res = RenderPipelineBuilder(device, ctx.compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(shader_desc)
                            .with_cull_mode(GPUCullMode::BACK)
                            .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                            .with_front_face(GPUFrontFace::CCW)
                            .with_depth_stencil(ds)
                            .with_label("shadow_depth_pipeline")
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    // 2. compile point light cubemap linear radial depth pipeline (front face CW due to Y-flipped projection)
    PipelineShaderDescriptor point_shader_desc{};
    point_shader_desc.module         = (desc.shaders_root / "Forward/ShadowDepth.slang").string();
    point_shader_desc.vertex_entry   = "vs_point";
    point_shader_desc.fragment_entry = "fs_point";

    GPUDepthStencilState point_ds{};
    point_ds.depth_compare       = GPUCompareFunction::LESS_EQUAL;
    point_ds.depth_write_enabled = true;
    point_ds.format              = cached_depth_format;

    auto point_res = RenderPipelineBuilder(device, ctx.compiler, ctx.file_loader)
                         .with_shader_cache(ctx.shader_cache)
                         .with_shader(point_shader_desc)
                         .with_target(GPUTextureFormat::R32FLOAT)
                         .with_cull_mode(GPUCullMode::BACK)
                         .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                         .with_front_face(GPUFrontFace::CW)
                         .with_depth_stencil(point_ds)
                         .with_label("point_shadow_depth_pipeline")
                         .build();
    if (!point_res) {
        spdlog::error("{}", point_res.error());
        pipeline.destroy();
        return false;
    }
    point_pipeline = std::move(*point_res);

    const auto& blayouts = pipeline.layout.bind_group_layouts;
    if (desc.cache) {
        geometry_cache = desc.cache;
        if (blayouts.size() > 1 && (!geometry_cache->get_layout().valid() || !geometry_cache->valid())) {
            geometry_cache->init(device, blayouts[1]);
        }
    } else {
        geometry_cache = make_ref<GeometryBindGroupCache>();
        geometry_cache->init(device, blayouts.size() > 1 ? blayouts[1].handle : GPUBindGroupLayoutHandle{});
    }

    return valid();
}

void ShadowMapPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    destroy_view_list(cached_spot_layer_views, cached_spot_array_view);
    destroy_view_list(cached_point_face_views, cached_point_cube_view);
    cached_spot_texture       = {};
    cached_point_texture      = {};
    cached_spot_shadows_slice = {};

    point_pipeline.destroy();
    pipeline.destroy();
    geometry_cache.reset();
    device = {};
}

ShadowMapData ShadowMapPass::add(
    FrameGraphBuilder& builder,
    const RenderView&  view,
    const RenderScene& scene,
    uint               cascade_count,
    uint               resolution,
    uint               local_resolution,
    View<uint>         shadow_mesh_indices,
    bool               has_visibility)
{
    Vector<uint> shadow_indices;
    if (has_visibility) {
        shadow_indices.assign(shadow_mesh_indices.begin(), shadow_mesh_indices.end());
    }
    // calculate directional light view-proj
    Vector3 light_dir = scene.directional_lights.empty()
                            ? glm::normalize(Vector3(0.6f, -1.0f, -0.5f))
                            : glm::normalize(scene.directional_lights[0].direction);

    Vector3   scene_center = Vector3(0.0f, 0.5f, 0.0f);
    Vector3   light_pos    = scene_center - light_dir * 30.0f;
    Matrix4x4 l_view       = glm::lookAt(light_pos, scene_center, Vector3(0.0f, 1.0f, 0.0f));
    Matrix4x4 l_proj       = glm::ortho(-15.0f, 15.0f, -15.0f, 15.0f, 0.1f, 60.0f);
    light_vp               = l_proj * l_view;

    ShadowCascadeData cascade_data{};
    cascade_data.light_view_proj = light_vp;

    // collect shadow-casting spot and point lights in exact SceneLighting order
    Vector<GPUSpotShadowData> spot_shadows;
    Vector<PointShadowJob>    point_jobs;
    for (const auto& ll : scene.local_lights) {
        if (!ll.cast_shadows || ll.range <= 0.0f) {
            continue;
        }
        if (ll.type == RenderLightType::SPOT && spot_shadows.size() < SceneLighting::MAX_SPOT_SHADOWS) {
            GPUSpotShadowData sd{};
            sd.light_view_proj = compute_spot_view_proj(ll);
            sd.bias            = 0.002f;
            sd.texel_size      = 1.0f / static_cast<float>(local_resolution);
            sd.range           = ll.range;
            spot_shadows.push_back(sd);
        } else if (ll.type == RenderLightType::POINT && point_jobs.size() < SceneLighting::MAX_POINT_SHADOWS) {
            point_jobs.push_back(PointShadowJob{ll.position, ll.range});
        }
    }

    uint spot_count  = static_cast<uint>(spot_shadows.size());
    uint point_count = static_cast<uint>(point_jobs.size());

    return builder.add_pass<ShadowMapData>(
        "ShadowMapPass",
        [&](ShadowMapData& data, FrameGraphPassBuilder& pass_builder) {
            data.spot_shadow_count  = spot_count;
            data.point_shadow_count = point_count;

            auto desc             = GPUTextureDescriptor{};
            desc.label            = "shadow_map_cascades";
            desc.size.width       = resolution;
            desc.size.height      = resolution;
            desc.size.depth       = 1;
            desc.array_layers     = cascade_count;
            desc.dimension        = GPUTextureDimension::x2D;
            desc.format           = cached_depth_format;
            desc.usage            = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
            data.shadow_map_array = pass_builder.create<FrameGraphTexture>(desc);
            data.shadow_map_array = pass_builder.render(data.shadow_map_array);

            if (spot_count > 0) {
                auto spot_desc         = GPUTextureDescriptor{};
                spot_desc.label        = "spot_shadow_maps";
                spot_desc.size.width   = local_resolution;
                spot_desc.size.height  = local_resolution;
                spot_desc.size.depth   = 1;
                spot_desc.array_layers = spot_count;
                spot_desc.dimension    = GPUTextureDimension::x2D;
                spot_desc.format       = cached_depth_format;
                spot_desc.usage        = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.spot_shadow_maps  = pass_builder.create<FrameGraphTexture>(spot_desc);
                data.spot_shadow_maps  = pass_builder.render(data.spot_shadow_maps);
            }

            if (point_count > 0) {
                auto point_desc         = GPUTextureDescriptor{};
                point_desc.label        = "point_shadow_cubes";
                point_desc.size.width   = local_resolution;
                point_desc.size.height  = local_resolution;
                point_desc.size.depth   = 1;
                point_desc.array_layers = point_count * 6;
                point_desc.dimension    = GPUTextureDimension::x2D;
                point_desc.format       = GPUTextureFormat::R32FLOAT;
                point_desc.usage        = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.point_shadow_cubes = pass_builder.create<FrameGraphTexture>(point_desc);
                data.point_shadow_cubes = pass_builder.render(data.point_shadow_cubes);

                auto pdepth_desc         = GPUTextureDescriptor{};
                pdepth_desc.label        = "point_shadow_depth";
                pdepth_desc.size.width   = local_resolution;
                pdepth_desc.size.height  = local_resolution;
                pdepth_desc.size.depth   = 1;
                pdepth_desc.array_layers = 1;
                pdepth_desc.dimension    = GPUTextureDimension::x2D;
                pdepth_desc.format       = cached_depth_format;
                pdepth_desc.usage        = GPUTextureUsage::RENDER_ATTACHMENT;
                data.point_shadow_depth  = pass_builder.create<FrameGraphTexture>(pdepth_desc);
                data.point_shadow_depth  = pass_builder.render(data.point_shadow_depth);
            }
        },
        [this, cascade_data, resolution, local_resolution, spot_shadows, point_jobs, &scene, has_visibility, shadow_indices = std::move(shadow_indices)](
            const ShadowMapData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid()) {
                return;
            }

            auto command = ctx->cmdlist;

            // 1. directional shadow map pass
            if (auto shadow_tex = resources.get<FrameGraphTexture>(data.shadow_map_array)) {
                render_shadow_pass_for_view<ShadowCascadeData, InstanceData>(
                    command, {}, shadow_tex->view, resolution, pipeline, geometry_cache, cascade_data, scene, shadow_indices, has_visibility, ctx);
            }

            // 2. spotlight shadow maps (2D array)
            cached_spot_shadows_slice = {};
            if (data.spot_shadow_maps.valid() && !spot_shadows.empty()) {
                if (ctx->arena) {
                    cached_spot_shadows_slice = ctx->arena->create_uniform(
                        spot_shadows.data(), spot_shadows.size() * sizeof(GPUSpotShadowData), 256, ctx->device);
                }

                if (auto spot_tex = resources.get<FrameGraphTexture>(data.spot_shadow_maps)) {
                    uint count = static_cast<uint>(spot_shadows.size());
                    if (cached_spot_texture != spot_tex->texture || cached_spot_layer_views.size() != count) {
                        destroy_view_list(cached_spot_layer_views, cached_spot_array_view);
                        cached_spot_texture = spot_tex->texture;

                        GPUTexture gpu_tex{};
                        gpu_tex.handle = spot_tex->texture;

                        GPUTextureViewDescriptor arr_vdesc{};
                        arr_vdesc.format            = cached_depth_format;
                        arr_vdesc.dimension         = GPUTextureViewDimension::x2D_ARRAY;
                        arr_vdesc.aspect            = GPUTextureAspect::DEPTH;
                        arr_vdesc.base_mip_level    = 0;
                        arr_vdesc.mip_level_count   = 1;
                        arr_vdesc.base_array_layer  = 0;
                        arr_vdesc.array_layer_count = count;
                        cached_spot_array_view      = gpu_tex.create_view(arr_vdesc);

                        for (uint i = 0; i < count; ++i) {
                            GPUTextureViewDescriptor lvdesc{};
                            lvdesc.format            = cached_depth_format;
                            lvdesc.dimension         = GPUTextureViewDimension::x2D;
                            lvdesc.aspect            = GPUTextureAspect::DEPTH;
                            lvdesc.base_mip_level    = 0;
                            lvdesc.mip_level_count   = 1;
                            lvdesc.base_array_layer  = i;
                            lvdesc.array_layer_count = 1;
                            cached_spot_layer_views.push_back(gpu_tex.create_view(lvdesc));
                        }
                    }

                    for (uint i = 0; i < count; ++i) {
                        ShadowCascadeData spot_cd{};
                        spot_cd.light_view_proj = spot_shadows[i].light_view_proj;
                        render_shadow_pass_for_view<ShadowCascadeData, InstanceData>(
                            command,
                            {},
                            cached_spot_layer_views[i].handle,
                            local_resolution,
                            pipeline,
                            geometry_cache,
                            spot_cd,
                            scene,
                            shadow_indices,
                            has_visibility,
                            ctx);
                    }
                }
            }

            // 3. point light shadow cubemaps (CUBE_ARRAY R32FLOAT, 6 faces per light)
            if (data.point_shadow_cubes.valid() && data.point_shadow_depth.valid() && !point_jobs.empty() && point_pipeline.valid()) {
                auto point_tex       = resources.get<FrameGraphTexture>(data.point_shadow_cubes);
                auto point_depth_tex = resources.get<FrameGraphTexture>(data.point_shadow_depth);
                if (point_tex && point_depth_tex) {
                    uint total_faces = static_cast<uint>(point_jobs.size()) * 6;
                    if (cached_point_texture != point_tex->texture || cached_point_face_views.size() != total_faces) {
                        destroy_view_list(cached_point_face_views, cached_point_cube_view);
                        cached_point_texture = point_tex->texture;

                        GPUTexture gpu_tex{};
                        gpu_tex.handle = point_tex->texture;

                        GPUTextureViewDescriptor cube_vdesc{};
                        cube_vdesc.format            = GPUTextureFormat::R32FLOAT;
                        cube_vdesc.dimension         = GPUTextureViewDimension::CUBE_ARRAY;
                        cube_vdesc.aspect            = GPUTextureAspect::COLOR;
                        cube_vdesc.base_mip_level    = 0;
                        cube_vdesc.mip_level_count   = 1;
                        cube_vdesc.base_array_layer  = 0;
                        cube_vdesc.array_layer_count = total_faces;
                        cached_point_cube_view       = gpu_tex.create_view(cube_vdesc);

                        for (uint i = 0; i < total_faces; ++i) {
                            GPUTextureViewDescriptor fvdesc{};
                            fvdesc.format            = GPUTextureFormat::R32FLOAT;
                            fvdesc.dimension         = GPUTextureViewDimension::x2D;
                            fvdesc.aspect            = GPUTextureAspect::COLOR;
                            fvdesc.base_mip_level    = 0;
                            fvdesc.mip_level_count   = 1;
                            fvdesc.base_array_layer  = i;
                            fvdesc.array_layer_count = 1;
                            cached_point_face_views.push_back(gpu_tex.create_view(fvdesc));
                        }
                    }

                    for (uint p = 0; p < static_cast<uint>(point_jobs.size()); ++p) {
                        const auto& job = point_jobs[p];
                        for (uint face = 0; face < 6; ++face) {
                            ShadowCascadeData point_cd{};
                            point_cd.light_view_proj     = compute_point_face_view_proj(job.position, job.range, face);
                            point_cd.light_pos_and_range = Vector4(job.position, job.range);
                            render_shadow_pass_for_view<ShadowCascadeData, InstanceData>(
                                command,
                                cached_point_face_views[p * 6 + face].handle,
                                point_depth_tex->view,
                                local_resolution,
                                point_pipeline,
                                geometry_cache,
                                point_cd,
                                scene,
                                shadow_indices,
                                has_visibility,
                                ctx);
                        }
                    }
                }
            }
        });
}
