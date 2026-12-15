#include <Lyra/Graphics/RHIInits.h>
#include <Lyra/Graphics/RHIUtils.h>
#include <Lyra/Rendering/Passes/GaussianSplatPass.h>

using namespace lyra;

struct alignas(16) GaussianSplatCullUniform
{
    Matrix4x4 view            = Matrix4x4(1.0f);
    Matrix4x4 proj            = Matrix4x4(1.0f);
    Matrix4x4 model           = Matrix4x4(1.0f);
    Vector4   camera_pos_near = Vector4(0.0f, 0.0f, 0.0f, 0.1f);
    Vector4   screen_opacity  = Vector4(1.0f, 1.0f, 1.0f, 0.0f);
    uint      splat_count     = 0;
    uint      pad0            = 0;
    uint      pad1            = 0;
    uint      pad2            = 0;
};

struct alignas(16) GaussianSplatRenderUniform
{
    Matrix4x4 view            = Matrix4x4(1.0f);
    Matrix4x4 proj            = Matrix4x4(1.0f);
    Matrix4x4 model           = Matrix4x4(1.0f);
    Vector4   camera_pos_near = Vector4(0.0f, 0.0f, 0.0f, 0.1f);
    Vector4   screen_opacity  = Vector4(1.0f, 1.0f, 1.0f, 0.0f);
    Vector4   focal_tan_fov   = Vector4(500.0f, 500.0f, 0.5f, 0.5f);
};

static GPUBuffer create_gsplat_buffer(GPUDevice device, GPUSize64 size, GPUBufferUsageFlags usage, CString label)
{
    GPUBufferDescriptor desc{};
    desc.label = label;
    desc.size  = std::max<GPUSize64>(size, 16);
    desc.usage = usage;
    return device.create_buffer(desc);
}

static void destroy_gsplat_buffer(GPUBuffer& buf)
{
    if (buf.valid()) {
        buf.destroy();
    }
    buf = {};
}

bool GaussianSplatPass::init(
    GPUDevice                  in_device,
    Compiler                   compiler,
    GPUTextureFormat           color_format,
    Optional<GPUTextureFormat> depth_format,
    ShaderCache*               shader_cache,
    FileLoader*                file_loader)
{
    if (valid() && cached_color_format == color_format && cached_depth_format == depth_format) {
        return true;
    }

    if (valid()) {
        destroy();
    }

    device              = in_device;
    cached_color_format = color_format;
    cached_depth_format = depth_format;

    if (!radix_sort.init(device, compiler, shader_cache, file_loader)) {
        return false;
    }

    PipelineShaderDescriptor cull_desc{};
    cull_desc.module        = "sys://Shaders/GaussianSplat/GaussianSplatCull.slang";
    cull_desc.compute_entry = "cs_cull_and_key";

    auto cull_res = ComputePipelineBuilder(device, compiler, file_loader)
                        .with_shader(cull_desc)
                        .with_shader_cache(shader_cache)
                        .with_label("gsplat_cull")
                        .build();
    if (!cull_res) {
        spdlog::error("{}", cull_res.error());
        radix_sort.destroy();
        return false;
    }
    cull_pipeline = std::move(*cull_res);

    PipelineShaderDescriptor render_desc{};
    render_desc.module         = "sys://Shaders/GaussianSplat/GaussianSplatRender.slang";
    render_desc.vertex_entry   = "vs_splat";
    render_desc.fragment_entry = "fs_splat";

    GPUColorTargetState color_state{};
    color_state.format       = color_format;
    color_state.write_mask   = GPUColorWrite::ALL;
    color_state.blend_enable = true;
    color_state.blend.color  = {GPUBlendOperation::ADD, GPUBlendFactor::ONE, GPUBlendFactor::ONE_MINUS_SRC_ALPHA};
    color_state.blend.alpha  = {GPUBlendOperation::ADD, GPUBlendFactor::ONE, GPUBlendFactor::ONE_MINUS_SRC_ALPHA};

    RenderPipelineBuilder builder(device, compiler, file_loader);
    builder.with_shader_cache(shader_cache)
        .with_shader(render_desc)
        .with_cull_mode(GPUCullMode::NONE)
        .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
        .with_front_face(GPUFrontFace::CCW)
        .with_target(color_state)
        .with_label("gsplat_render");

    if (depth_format.has_value()) {
        builder.with_depth_stencil(*depth_format, false, GPUCompareFunction::LESS_EQUAL);
    }

    auto render_res = builder.build();
    if (!render_res) {
        spdlog::error("{}", render_res.error());
        cull_pipeline.destroy();
        radix_sort.destroy();
        return false;
    }
    render_pipeline = std::move(*render_res);

    visible_count      = create_gsplat_buffer(device, sizeof(uint) * 4, GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST, "gsplat_visible_count");
    draw_indirect_args = create_gsplat_buffer(device, sizeof(GPUDrawIndirectCommand), GPUBufferUsage::STORAGE | GPUBufferUsage::INDIRECT | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST, "gsplat_draw_indirect");
    dummy_sh_rest      = create_gsplat_buffer(device, sizeof(Vector4), GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_DST, "gsplat_dummy_sh_rest");

    return valid();
}

void GaussianSplatPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    render_pipeline.destroy();
    cull_pipeline.destroy();
    radix_sort.destroy();
    destroy_scratch();
    destroy_gsplat_buffer(visible_count);
    destroy_gsplat_buffer(draw_indirect_args);
    destroy_gsplat_buffer(dummy_sh_rest);
    device = {};
}

void GaussianSplatPass::destroy_scratch()
{
    destroy_gsplat_buffer(sort_keys);
    destroy_gsplat_buffer(sort_values);
    splat_capacity = 0;
}

void GaussianSplatPass::ensure_capacity(uint max_splats)
{
    if (!device.valid() || max_splats <= splat_capacity) {
        return;
    }

    destroy_scratch();
    const GPUSize64 bytes = static_cast<GPUSize64>(max_splats) * sizeof(uint);
    sort_keys             = create_gsplat_buffer(device, bytes, GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST, "gsplat_sort_keys");
    sort_values           = create_gsplat_buffer(device, bytes, GPUBufferUsage::STORAGE | GPUBufferUsage::COPY_SRC | GPUBufferUsage::COPY_DST, "gsplat_sort_values");
    splat_capacity        = max_splats;
    radix_sort.ensure_capacity(max_splats);
}

GaussianSplatPassData GaussianSplatPass::add(FrameGraphBuilder& builder, const GaussianSplatPassParams& params)
{
    GaussianSplatPassData result{};
    const usize           splat_item_count = params.has_visibility ? params.visible_splat_indices.size() : params.scene.gaussian_splats.size();
    if (!valid() || !params.color_target.valid() || params.scene.gaussian_splats.empty() || splat_item_count == 0) {
        result.color_output = params.color_target;
        result.depth_output = params.depth_target;
        return result;
    }

    Vector<uint> visible_indices;
    if (params.has_visibility) {
        visible_indices.assign(params.visible_splat_indices.begin(), params.visible_splat_indices.end());
    }

    uint max_splats = 0;
    for (usize i = 0; i < splat_item_count; ++i) {
        const uint idx = params.has_visibility ? visible_indices[i] : static_cast<uint>(i);
        if (idx >= static_cast<uint>(params.scene.gaussian_splats.size())) {
            continue;
        }
        const auto& prim = params.scene.gaussian_splats[idx];
        if (prim.geometry.valid()) {
            max_splats = std::max(max_splats, prim.geometry.splat_count);
        }
    }
    if (max_splats == 0) {
        result.color_output = params.color_target;
        result.depth_output = params.depth_target;
        return result;
    }

    ensure_capacity(max_splats);

    const float width  = static_cast<float>(std::max(1u, params.view.render_extent.width));
    const float height = static_cast<float>(std::max(1u, params.view.render_extent.height));

    // Derive focal length and tan_half_fov from projection matrix
    const float proj_00   = std::abs(params.view.projection[0][0]);
    const float proj_11   = std::abs(params.view.projection[1][1]);
    const float tan_fov_x = (proj_00 > 1e-5f) ? (1.0f / proj_00) : 0.5f;
    const float tan_fov_y = (proj_11 > 1e-5f) ? (1.0f / proj_11) : 0.5f;
    const float focal_x   = 0.5f * width * proj_00;
    const float focal_y   = 0.5f * height * proj_11;

    return builder.add_pass<GaussianSplatPassData>(
        "GaussianSplatPass",
        [&](GaussianSplatPassData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_output = pass_builder.render(params.color_target);
            if (params.depth_target.valid() && cached_depth_format.has_value()) {
                data.depth_output = pass_builder.render(params.depth_target);
            }
        },
        [this, params, width, height, focal_x, focal_y, tan_fov_x, tan_fov_y, visible_indices = std::move(visible_indices)](
            const GaussianSplatPassData& data, FrameGraphResources& res, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !ctx->arena) {
                return;
            }
            auto& cmd   = ctx->cmdlist;
            auto& arena = *ctx->arena;

            const auto color_tex = res.get<FrameGraphTexture>(data.color_output);
            if (!color_tex) {
                return;
            }

            const bool use_depth = data.depth_output.valid() && cached_depth_format.has_value();
            const auto depth_tex = use_depth ? res.get<FrameGraphTexture>(data.depth_output) : nullptr;

            bool first_clear = (params.color_load_op == GPULoadOp::CLEAR);

            const usize draw_count = params.has_visibility ? visible_indices.size() : params.scene.gaussian_splats.size();
            for (usize i = 0; i < draw_count; ++i) {
                const uint idx = params.has_visibility ? visible_indices[i] : static_cast<uint>(i);
                if (idx >= static_cast<uint>(params.scene.gaussian_splats.size())) {
                    continue;
                }
                const auto& prim = params.scene.gaussian_splats[idx];
                if (!prim.geometry.valid()) {
                    continue;
                }

                const uint  splat_count   = prim.geometry.splat_count;
                const uint  sh_degree     = std::min(prim.geometry.sh_degree, params.max_sh_degree);
                const float opacity_scale = std::clamp(prim.opacity_scale * params.opacity_scale, 0.0f, 2.0f);

                // 1. Reset visible counter to 0
                cmd.clear_buffer(visible_count, 0u, sizeof(uint) * 4u);
                cmd.resource_barrier(state_transition(
                    visible_count.handle,
                    copy_dst_buffer_state(),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

                // 2. Frustum cull & emit (sortable_depth_desc, splat_index)
                {
                    GaussianSplatCullUniform cull_u{};
                    cull_u.view            = params.view.view;
                    cull_u.proj            = params.view.projection;
                    cull_u.model           = prim.transform;
                    cull_u.camera_pos_near = Vector4(params.view.camera_position, params.view.near_plane);
                    cull_u.screen_opacity  = Vector4(width, height, opacity_scale, static_cast<float>(sh_degree));
                    cull_u.splat_count     = splat_count;

                    const GPUBufferSlice cull_ub = arena.create_uniform(cull_u, 256, device);

                    Array<GPUBindGroupEntry, 5> entries{};
                    entries[0].type          = GPUResourceType::BUFFER;
                    entries[0].binding       = 0;
                    entries[0].buffer.buffer = cull_ub.buffer;
                    entries[0].buffer.offset = cull_ub.offset;
                    entries[0].buffer.size   = cull_ub.size;

                    entries[1].type          = GPUResourceType::BUFFER;
                    entries[1].binding       = 1;
                    entries[1].buffer.buffer = prim.geometry.splats.buffer;
                    entries[1].buffer.offset = prim.geometry.splats.offset;
                    entries[1].buffer.size   = prim.geometry.splats.size;

                    entries[2].type          = GPUResourceType::BUFFER;
                    entries[2].binding       = 2;
                    entries[2].buffer.buffer = sort_keys.handle;

                    entries[3].type          = GPUResourceType::BUFFER;
                    entries[3].binding       = 3;
                    entries[3].buffer.buffer = sort_values.handle;

                    entries[4].type          = GPUResourceType::BUFFER;
                    entries[4].binding       = 4;
                    entries[4].buffer.buffer = visible_count.handle;

                    GPUBindGroupDescriptor bg_desc{};
                    bg_desc.layout  = cull_pipeline.layout.get_bind_group_layout(0);
                    bg_desc.entries = entries;
                    GPUBindGroup bg = arena.allocate(bg_desc, device);

                    cmd.set_pipeline(cull_pipeline);
                    cmd.set_bind_group(0, bg);
                    cmd.dispatch_workgroups((splat_count + 255u) / 256u, 1u, 1u);
                }

                cmd.resource_barrier(state_transition(
                    visible_count.handle,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    shader_resource_buffer_state(GPUBarrierSync::COMPUTE)));
                cmd.resource_barrier(state_transition(
                    sort_keys.handle,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));
                cmd.resource_barrier(state_transition(
                    sort_values.handle,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE)));

                // 3. Indirect GPU Radix Sort + emit GPUDrawIndirectCommand{6, visible_count, 0, 0}
                radix_sort.execute_indirect(
                    cmd,
                    arena,
                    sort_keys.handle,
                    sort_values.handle,
                    visible_count.handle,
                    splat_count,
                    0u,
                    draw_indirect_args.handle);

                cmd.resource_barrier(state_transition(
                    draw_indirect_args.handle,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    indirect_argument_state()));
                cmd.resource_barrier(state_transition(
                    sort_values.handle,
                    unordered_access_buffer_state(GPUBarrierSync::COMPUTE),
                    shader_resource_buffer_state(GPUBarrierSync::VERTEX_SHADING)));

                // 4. Splat rasterization pass
                {
                    GPURenderPassColorAttachment color_att{};
                    color_att.view        = color_tex->view;
                    color_att.load_op     = first_clear ? GPULoadOp::CLEAR : GPULoadOp::LOAD;
                    color_att.store_op    = GPUStoreOp::STORE;
                    color_att.clear_value = {0.0f, 0.0f, 0.0f, 1.0f};
                    first_clear           = false;

                    GPURenderPassDepthStencilAttachment depth_att{};
                    if (depth_tex) {
                        depth_att.view            = depth_tex->view;
                        depth_att.depth_load_op   = GPULoadOp::LOAD;
                        depth_att.depth_store_op  = GPUStoreOp::STORE;
                        depth_att.depth_read_only = true;
                    }

                    GPURenderPassDescriptor rp_desc{};
                    rp_desc.label                    = "gaussian_splat_render";
                    rp_desc.color_attachments        = {color_att};
                    rp_desc.depth_stencil_attachment = depth_att;

                    GaussianSplatRenderUniform render_u{};
                    render_u.view            = params.view.view;
                    render_u.proj            = params.view.projection;
                    render_u.model           = prim.transform;
                    render_u.camera_pos_near = Vector4(params.view.camera_position, params.view.near_plane);
                    render_u.screen_opacity  = Vector4(width, height, opacity_scale, static_cast<float>(sh_degree));
                    render_u.focal_tan_fov   = Vector4(focal_x, focal_y, tan_fov_x, tan_fov_y);

                    const GPUBufferSlice render_ub = arena.create_uniform(render_u, 256, device);

                    Array<GPUBindGroupEntry, 4> entries{};
                    entries[0].type          = GPUResourceType::BUFFER;
                    entries[0].binding       = 0;
                    entries[0].buffer.buffer = render_ub.buffer;
                    entries[0].buffer.offset = render_ub.offset;
                    entries[0].buffer.size   = render_ub.size;

                    entries[1].type          = GPUResourceType::BUFFER;
                    entries[1].binding       = 1;
                    entries[1].buffer.buffer = prim.geometry.splats.buffer;
                    entries[1].buffer.offset = prim.geometry.splats.offset;
                    entries[1].buffer.size   = prim.geometry.splats.size;

                    const bool has_sh        = prim.geometry.sh_rest.valid();
                    entries[2].type          = GPUResourceType::BUFFER;
                    entries[2].binding       = 2;
                    entries[2].buffer.buffer = has_sh ? prim.geometry.sh_rest.buffer : dummy_sh_rest.handle;
                    entries[2].buffer.offset = has_sh ? prim.geometry.sh_rest.offset : 0u;
                    entries[2].buffer.size   = has_sh ? prim.geometry.sh_rest.size : 0u;

                    entries[3].type          = GPUResourceType::BUFFER;
                    entries[3].binding       = 3;
                    entries[3].buffer.buffer = sort_values.handle;

                    GPUBindGroupDescriptor bg_desc{};
                    bg_desc.layout  = render_pipeline.layout.get_bind_group_layout(0);
                    bg_desc.entries = entries;
                    GPUBindGroup bg = arena.allocate(bg_desc, device);

                    cmd.begin_render_pass(rp_desc);
                    cmd.set_pipeline(render_pipeline);
                    cmd.set_viewport(0.0f, 0.0f, width, height, 0.0f, 1.0f);
                    cmd.set_scissor_rect(0, 0, static_cast<uint>(width), static_cast<uint>(height));
                    cmd.set_bind_group(0, bg);
                    cmd.draw_indirect(draw_indirect_args, 0u, 1u);
                    cmd.end_render_pass();
                }
            }
        });
}
