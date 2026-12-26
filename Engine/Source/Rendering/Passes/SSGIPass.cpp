#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/Passes/SSGIPass.h>

using namespace lyra;

struct alignas(16) SSGIUniform
{
    Matrix4x4 inv_view_proj  = Matrix4x4(1.0f);
    Matrix4x4 view_proj      = Matrix4x4(1.0f);
    Matrix4x4 prev_view_proj = Matrix4x4(1.0f);
    Matrix4x4 view_matrix    = Matrix4x4(1.0f);

    Vector2 screen_res     = Vector2(1.0f, 1.0f);
    Vector2 inv_screen_res = Vector2(1.0f, 1.0f);
    Vector2 proj_scale     = Vector2(1.0f, 1.0f);
    float   near_plane     = 0.1f;
    float   far_plane      = 1000.0f;

    float radius             = 1.5f;
    float thickness          = 0.35f;
    float ao_intensity       = 1.0f;
    float indirect_intensity = 1.0f;

    float temporal_blend = 0.85f;
    uint  num_directions = 4u;
    uint  num_steps      = 8u;
    uint  frame_index    = 0u;

    uint has_motion_vectors = 0u;
    uint has_normal_tex     = 0u;
    uint has_albedo_tex     = 0u;
    uint has_history        = 0u;

    uint debug_mode   = 0u;
    uint spatial_step = 1u;
    uint _pad0        = 0u;
    uint _pad1        = 0u;
};

static SSGIUniform build_ssgi_uniform(
    const SSGIPassParams& params,
    GPUExtent2D           extent,
    uint                  frame_index,
    bool                  has_history)
{
    SSGIUniform u{};
    u.inv_view_proj  = params.view.inv_view_projection;
    u.view_proj      = params.view.view_projection;
    u.prev_view_proj = params.view.prev_view_projection;
    u.view_matrix    = params.view.view;

    const float w    = static_cast<float>(std::max(1u, extent.width));
    const float h    = static_cast<float>(std::max(1u, extent.height));
    u.screen_res     = Vector2(w, h);
    u.inv_screen_res = Vector2(1.0f / w, 1.0f / h);
    u.proj_scale     = Vector2(std::abs(params.view.projection[0][0]), std::abs(params.view.projection[1][1]));
    if (u.proj_scale.x < 1e-4f) {
        u.proj_scale.x = 1.0f;
    }
    if (u.proj_scale.y < 1e-4f) {
        u.proj_scale.y = 1.0f;
    }
    u.near_plane = params.view.near_plane;
    u.far_plane  = params.view.far_plane;

    u.radius             = std::clamp(params.radius, 0.1f, 16.0f);
    u.thickness          = std::clamp(params.thickness, 0.02f, 4.0f);
    u.ao_intensity       = std::clamp(params.ao_intensity, 0.0f, 2.0f);
    u.indirect_intensity = std::clamp(params.indirect_intensity, 0.0f, 5.0f);
    u.temporal_blend     = std::clamp(params.temporal_blend, 0.0f, 0.98f);
    u.num_directions     = std::clamp(params.num_directions, 1u, 8u);
    u.num_steps          = std::clamp(params.num_steps, 2u, 16u);
    u.frame_index        = frame_index;
    u.has_motion_vectors = params.motion_target.valid() ? 1u : 0u;
    u.has_normal_tex     = params.normal_target.valid() ? 1u : 0u;
    u.has_albedo_tex     = params.albedo_target.valid() ? 1u : 0u;
    u.has_history        = has_history ? 1u : 0u;
    u.debug_mode         = static_cast<uint>(params.debug_mode);
    u.spatial_step       = 1u;
    return u;
}

bool SSGIPass::init(const RenderInitContext& ctx, const SSGIPassDesc& desc)
{
    if (!ctx.system_resources || !ctx.system_resources->valid()) {
        return false;
    }

    if (valid()) {
        if (cached_color_format == desc.color_format) {
            return true;
        }
        destroy();
    }

    device              = ctx.device;
    cached_color_format = desc.color_format;

    if (!device.valid()) {
        return false;
    }

    linear_sampler = ctx.system_resources->samplers->get_linear_clamp();
    point_sampler  = ctx.system_resources->samplers->get_nearest_clamp();

    {
        GPUTextureDescriptor tdesc{};
        tdesc.label           = "ssgi_fallback_motion";
        tdesc.size            = {1, 1, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RG16FLOAT;
        tdesc.usage           = GPUTextureUsage::TEXTURE_BINDING;
        tdesc.mip_level_count = 1;
        fallback_motion_tex   = device.create_texture(tdesc);
        fallback_motion_view  = fallback_motion_tex.create_view();

        auto cmd_desc  = GPUCommandBufferDescriptor{};
        cmd_desc.label = "ssgi_fallback_init_cmd";
        cmd_desc.queue = GPUQueueType::DEFAULT;
        auto cmdbuf    = device.create_command_buffer(cmd_desc);
        cmdbuf.resource_barrier(state_transition(
            fallback_motion_tex,
            undefined_texture_state(),
            shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        cmdbuf.submit();
        device.wait();
    }

    auto build_cs = [&](CString module_path, CString label) -> ComputePipelineBundle {
        PipelineShaderDescriptor desc{};
        desc.module        = module_path;
        desc.compute_entry = "csmain";
        auto res           = ComputePipelineBuilder(device, ctx.compiler, ctx.file_loader)
                                 .with_shader_cache(ctx.shader_cache)
                                 .with_shader(desc)
                                 .with_label(label)
                                 .build();
        if (!res) {
            spdlog::error("{}", res.error());
            return {};
        }
        return std::move(*res);
    };

    gtao_pipeline      = build_cs("sys://Shaders/GI/SSGIGTAO.slang", "ssgi_gtao_pipeline");
    temporal_pipeline  = build_cs("sys://Shaders/GI/SSGITemporal.slang", "ssgi_temporal_pipeline");
    spatial_pipeline   = build_cs("sys://Shaders/GI/SSGISpatial.slang", "ssgi_spatial_pipeline");
    composite_pipeline = build_cs("sys://Shaders/GI/SSGIComposite.slang", "ssgi_composite_pipeline");

    return valid();
}

void SSGIPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    view_histories.clear([this](SSGIHistory& history) {
        retire_history(history, nullptr);
    });

    fallback_motion_view.destroy();
    fallback_motion_view = {};
    fallback_motion_tex.destroy();
    fallback_motion_tex = {};

    composite_pipeline.destroy();
    spatial_pipeline.destroy();
    temporal_pipeline.destroy();
    gtao_pipeline.destroy();
    point_sampler  = {};
    linear_sampler = {};

    device = {};
}

void SSGIPass::reset_history()
{
    view_histories.for_each([](RenderViewID, PerViewResourceMap<SSGIHistory>::Entry& entry) {
        entry.resource.valid = false;
    });
}

void SSGIPass::reset_history(RenderViewID view_id)
{
    if (auto history = view_histories.find(view_id)) {
        history->valid = false;
    }
}

void SSGIPass::gc_histories(ulong max_unused_frames, ResourceRetire* retire)
{
    view_histories.gc(max_unused_frames, [this, retire](SSGIHistory& history) {
        retire_history(history, retire);
    });
}

void SSGIPass::retire_history(SSGIHistory& history, ResourceRetire* retire)
{
    if (retire != nullptr) {
        for (uint i = 0; i < 2; ++i) {
            if (history.history_views[i].valid()) {
                retire->retire(history.history_views[i]);
                history.history_views[i] = {};
            }
            if (history.history_textures[i].valid()) {
                retire->retire(history.history_textures[i]);
                history.history_textures[i] = {};
            }
            if (history.prev_depth_views[i].valid()) {
                retire->retire(history.prev_depth_views[i]);
                history.prev_depth_views[i] = {};
            }
            if (history.prev_depth_textures[i].valid()) {
                retire->retire(history.prev_depth_textures[i]);
                history.prev_depth_textures[i] = {};
            }
        }
    } else {
        if (device.valid()) {
            device.wait();
        }
        for (uint i = 0; i < 2; ++i) {
            if (history.history_views[i].valid()) {
                history.history_views[i].destroy();
                history.history_views[i] = {};
            }
            if (history.history_textures[i].valid()) {
                history.history_textures[i].destroy();
                history.history_textures[i] = {};
            }
            if (history.prev_depth_views[i].valid()) {
                history.prev_depth_views[i].destroy();
                history.prev_depth_views[i] = {};
            }
            if (history.prev_depth_textures[i].valid()) {
                history.prev_depth_textures[i].destroy();
                history.prev_depth_textures[i] = {};
            }
        }
    }
    history.index = 0u;
    history.valid = false;
}

SSGIPass::SSGIHistory SSGIPass::create_history(GPUExtent2D extent)
{
    SSGIHistory history{};
    if (extent.width == 0 || extent.height == 0 || !device.valid()) {
        return history;
    }

    for (uint i = 0; i < 2; ++i) {
        {
            GPUTextureDescriptor tdesc{};
            tdesc.label                 = (i == 0) ? "ssgi_history_0" : "ssgi_history_1";
            tdesc.size                  = {extent.width, extent.height, 1};
            tdesc.dimension             = GPUTextureDimension::x2D;
            tdesc.format                = GPUTextureFormat::RGBA16FLOAT;
            tdesc.usage                 = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            tdesc.mip_level_count       = 1;
            history.history_textures[i] = device.create_texture(tdesc);
            history.history_views[i]    = history.history_textures[i].create_view();
        }
        {
            GPUTextureDescriptor tdesc{};
            tdesc.label                    = (i == 0) ? "ssgi_prev_depth_0" : "ssgi_prev_depth_1";
            tdesc.size                     = {extent.width, extent.height, 1};
            tdesc.dimension                = GPUTextureDimension::x2D;
            tdesc.format                   = GPUTextureFormat::R32FLOAT;
            tdesc.usage                    = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            tdesc.mip_level_count          = 1;
            history.prev_depth_textures[i] = device.create_texture(tdesc);
            history.prev_depth_views[i]    = history.prev_depth_textures[i].create_view();
        }
    }

    auto cmd_desc  = GPUCommandBufferDescriptor{};
    cmd_desc.label = "ssgi_history_init_cmd";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);
    for (uint i = 0; i < 2; ++i) {
        if (history.history_textures[i].valid()) {
            cmdbuf.resource_barrier(state_transition(
                history.history_textures[i],
                undefined_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        }
        if (history.prev_depth_textures[i].valid()) {
            cmdbuf.resource_barrier(state_transition(
                history.prev_depth_textures[i],
                undefined_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        }
    }
    cmdbuf.submit();
    device.wait();

    history.index = 0u;
    history.valid = false;
    return history;
}

SSGIPassData SSGIPass::add(FrameGraphBuilder& builder, const SSGIPassParams& params, ResourceRetire* retire)
{
    SSGIPassData result{};
    if (!valid() || !params.color_target.valid() || !params.depth_target.valid() ||
        params.view.render_extent.width == 0 || params.view.render_extent.height == 0) {
        result.color_output = params.color_target;
        return result;
    }

    const GPUExtent2D extent = params.view.render_extent;
    auto&             entry  = view_histories.get_or_create(
        params.view.view_id,
        extent,
        [this](GPUExtent2D ext) {
            return create_history(ext);
        },
        [this, retire](SSGIHistory& old) {
            retire_history(old, retire);
        });

    auto& history = entry.resource;
    if (!history.history_textures[0].valid() || !history.history_textures[1].valid() ||
        !history.prev_depth_textures[0].valid() || !history.prev_depth_textures[1].valid()) {
        result.color_output = params.color_target;
        return result;
    }

    const uint read_idx  = history.index;
    const uint write_idx = 1u - history.index;
    const bool use_hist  = history.valid;

    const uint       current_frame = history.frame_index++;
    const auto       uniform_data  = build_ssgi_uniform(params, extent, current_frame, use_hist);
    const uint       groups_x      = (extent.width + 7u) / 8u;
    const uint       groups_y      = (extent.height + 7u) / 8u;
    GPUTextureFormat out_fmt       = cached_color_format;

    FrameGraphTexture imported_hist_read{};
    imported_hist_read.texture = history.history_textures[read_idx];
    imported_hist_read.view    = history.history_views[read_idx];
    imported_hist_read.format  = GPUTextureFormat::RGBA16FLOAT;
    imported_hist_read.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    FrameGraphTexture imported_hist_write{};
    imported_hist_write.texture = history.history_textures[write_idx];
    imported_hist_write.view    = history.history_views[write_idx];
    imported_hist_write.format  = GPUTextureFormat::RGBA16FLOAT;
    imported_hist_write.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    FrameGraphTexture imported_depth_read{};
    imported_depth_read.texture = history.prev_depth_textures[read_idx];
    imported_depth_read.view    = history.prev_depth_views[read_idx];
    imported_depth_read.format  = GPUTextureFormat::R32FLOAT;
    // The temporal pass is the last user of the previous frame's depth output.
    imported_depth_read.state = use_hist ? unordered_access_texture_state(GPUBarrierSync::COMPUTE)
                                         : shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    FrameGraphTexture imported_depth_write{};
    imported_depth_write.texture = history.prev_depth_textures[write_idx];
    imported_depth_write.view    = history.prev_depth_views[write_idx];
    imported_depth_write.format  = GPUTextureFormat::R32FLOAT;
    imported_depth_write.state   = shader_resource_texture_state(GPUBarrierSync::COMPUTE);

    auto hist_read_h   = builder.import(imported_hist_read);
    auto hist_write_h  = builder.import(imported_hist_write);
    auto depth_read_h  = builder.import(imported_depth_read);
    auto depth_write_h = builder.import(imported_depth_write);

    // Stage 1: GTAO + 1-bounce Screen-Space GI
    auto gtao_data = builder.add_pass<SSGIPassData>(
        "SSGIGTAO",
        [&](SSGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input = pb.sample(params.color_target);
            data.depth_tex   = pb.sample(params.depth_target);
            if (params.normal_target.valid()) {
                data.normal_tex = pb.sample(params.normal_target);
            }

            GPUTextureDescriptor raw_desc{};
            raw_desc.label           = "ssgi_raw";
            raw_desc.size            = {extent.width, extent.height, 1};
            raw_desc.dimension       = GPUTextureDimension::x2D;
            raw_desc.format          = GPUTextureFormat::RGBA16FLOAT;
            raw_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
            raw_desc.mip_level_count = 1;
            data.raw_ssgi_tex        = pb.write(pb.create<FrameGraphTexture>(raw_desc));
        },
        [this, uniform_data, groups_x, groups_y](
            const SSGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            auto param_buf = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 7> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = param_buf;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = resources.get<FrameGraphTexture>(data.color_input)->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = resources.get<FrameGraphTexture>(data.depth_tex)->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = data.normal_tex.valid()
                                     ? resources.get<FrameGraphTexture>(data.normal_tex)->view
                                     : resources.get<FrameGraphTexture>(data.color_input)->view;

            entries[4].type    = GPUResourceType::SAMPLER;
            entries[4].binding = 4;
            entries[4].sampler = linear_sampler;

            entries[5].type    = GPUResourceType::SAMPLER;
            entries[5].binding = 5;
            entries[5].sampler = point_sampler;

            entries[6].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[6].binding = 6;
            entries[6].texture = resources.get<FrameGraphTexture>(data.raw_ssgi_tex)->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ssgi_gtao_bg";
            bg_desc.layout  = gtao_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(gtao_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(groups_x, groups_y, 1u);
        });

    // Stage 2: Temporal Reprojection & Neighborhood Clamping (writes pre-spatial history into hist_write_h)
    auto temp_data = builder.add_pass<SSGIPassData>(
        "SSGITemporal",
        [&](SSGIPassData& data, FrameGraphPassBuilder& pb) {
            data.raw_ssgi_tex         = pb.sample(gtao_data.raw_ssgi_tex);
            data.depth_tex            = pb.sample(params.depth_target);
            data.history_read_tex     = pb.sample(hist_read_h);
            data.prev_depth_read_tex  = pb.sample(depth_read_h);
            data.history_write_tex    = pb.write(hist_write_h);
            data.prev_depth_write_tex = pb.write(depth_write_h);
            if (params.motion_target.valid()) {
                data.motion_tex = pb.sample(params.motion_target);
            }
        },
        [this, uniform_data, groups_x, groups_y](
            const SSGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            auto param_buf = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 9> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = param_buf;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = resources.get<FrameGraphTexture>(data.raw_ssgi_tex)->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = resources.get<FrameGraphTexture>(data.depth_tex)->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = data.motion_tex.valid()
                                     ? resources.get<FrameGraphTexture>(data.motion_tex)->view
                                     : fallback_motion_view.handle;

            entries[4].type    = GPUResourceType::TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = resources.get<FrameGraphTexture>(data.history_read_tex)->view;

            entries[5].type    = GPUResourceType::TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = resources.get<FrameGraphTexture>(data.prev_depth_read_tex)->view;

            entries[6].type    = GPUResourceType::SAMPLER;
            entries[6].binding = 6;
            entries[6].sampler = linear_sampler;

            entries[7].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[7].binding = 7;
            entries[7].texture = resources.get<FrameGraphTexture>(data.history_write_tex)->view;

            entries[8].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[8].binding = 8;
            entries[8].texture = resources.get<FrameGraphTexture>(data.prev_depth_write_tex)->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ssgi_temporal_bg";
            bg_desc.layout  = temporal_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(temporal_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(groups_x, groups_y, 1u);
        });

    // Stage 3a & 3b: Two-pass À-Trous Joint Bilateral Spatial Filter (stride 1 -> stride 2)
    auto add_spatial_pass = [&](CString pass_name, CString out_label, FrameGraphHandle<FrameGraphTexture> input_h, uint step) {
        SSGIUniform spatial_u  = uniform_data;
        spatial_u.spatial_step = step;

        return builder.add_pass<SSGIPassData>(
            pass_name,
            [&](SSGIPassData& data, FrameGraphPassBuilder& pb) {
                data.accum_ssgi_tex = pb.sample(input_h);
                data.depth_tex      = pb.sample(params.depth_target);
                if (params.normal_target.valid()) {
                    data.normal_tex = pb.sample(params.normal_target);
                }

                GPUTextureDescriptor sp_desc{};
                sp_desc.label           = out_label;
                sp_desc.size            = {extent.width, extent.height, 1};
                sp_desc.dimension       = GPUTextureDimension::x2D;
                sp_desc.format          = GPUTextureFormat::RGBA16FLOAT;
                sp_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING;
                sp_desc.mip_level_count = 1;
                data.spatial_ssgi_tex   = pb.write(pb.create<FrameGraphTexture>(sp_desc));
            },
            [this, spatial_u, groups_x, groups_y](
                const SSGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
                if (!ctx || !ctx->cmdlist.handle.valid()) {
                    return;
                }
                auto param_buf = ctx->create_uniform(spatial_u);

                Array<GPUBindGroupEntry, 5> entries{};
                entries[0].type    = GPUResourceType::BUFFER;
                entries[0].binding = 0;
                entries[0].buffer  = param_buf;

                entries[1].type    = GPUResourceType::TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = resources.get<FrameGraphTexture>(data.accum_ssgi_tex)->view;

                entries[2].type    = GPUResourceType::TEXTURE;
                entries[2].binding = 2;
                entries[2].texture = resources.get<FrameGraphTexture>(data.depth_tex)->view;

                entries[3].type    = GPUResourceType::TEXTURE;
                entries[3].binding = 3;
                entries[3].texture = data.normal_tex.valid()
                                         ? resources.get<FrameGraphTexture>(data.normal_tex)->view
                                         : resources.get<FrameGraphTexture>(data.accum_ssgi_tex)->view;

                entries[4].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[4].binding = 4;
                entries[4].texture = resources.get<FrameGraphTexture>(data.spatial_ssgi_tex)->view;

                GPUBindGroupDescriptor bg_desc{};
                bg_desc.label   = "ssgi_spatial_bg";
                bg_desc.layout  = spatial_pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                auto command = ctx->cmdlist;
                command.set_pipeline(spatial_pipeline);
                command.set_bind_group(0, bg);
                command.dispatch_workgroups(groups_x, groups_y, 1u);
            });
    };

    auto spatial0_data = add_spatial_pass("SSGISpatial0", "ssgi_spatial_0", temp_data.history_write_tex, 1u);
    auto spatial1_data = add_spatial_pass("SSGISpatial1", "ssgi_spatial_1", spatial0_data.spatial_ssgi_tex, 2u);

    // Stage 4: HDR Composite onto SceneTargets::color
    auto comp_data = builder.add_pass<SSGIPassData>(
        "SSGIComposite",
        [&](SSGIPassData& data, FrameGraphPassBuilder& pb) {
            data.color_input      = pb.sample(params.color_target);
            data.depth_tex        = pb.sample(params.depth_target);
            data.spatial_ssgi_tex = pb.sample(spatial1_data.spatial_ssgi_tex);
            if (params.albedo_target.valid()) {
                data.albedo_tex = pb.sample(params.albedo_target);
            }

            GPUTextureDescriptor out_desc{};
            out_desc.label           = "ssgi_color_output";
            out_desc.size            = {extent.width, extent.height, 1};
            out_desc.dimension       = GPUTextureDimension::x2D;
            out_desc.format          = out_fmt;
            out_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::RENDER_ATTACHMENT;
            out_desc.mip_level_count = 1;
            data.color_output        = pb.write(pb.create<FrameGraphTexture>(out_desc));
        },
        [this, uniform_data, groups_x, groups_y](
            const SSGIPassData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }
            auto param_buf = ctx->create_uniform(uniform_data);

            Array<GPUBindGroupEntry, 6> entries{};
            entries[0].type    = GPUResourceType::BUFFER;
            entries[0].binding = 0;
            entries[0].buffer  = param_buf;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = resources.get<FrameGraphTexture>(data.color_input)->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = resources.get<FrameGraphTexture>(data.depth_tex)->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = resources.get<FrameGraphTexture>(data.spatial_ssgi_tex)->view;

            entries[4].type    = GPUResourceType::TEXTURE;
            entries[4].binding = 4;
            entries[4].texture = data.albedo_tex.valid()
                                     ? resources.get<FrameGraphTexture>(data.albedo_tex)->view
                                     : resources.get<FrameGraphTexture>(data.color_input)->view;

            entries[5].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = resources.get<FrameGraphTexture>(data.color_output)->view;

            GPUBindGroupDescriptor bg_desc{};
            bg_desc.label   = "ssgi_composite_bg";
            bg_desc.layout  = composite_pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto command = ctx->cmdlist;
            command.set_pipeline(composite_pipeline);
            command.set_bind_group(0, bg);
            command.dispatch_workgroups(groups_x, groups_y, 1u);
        });

    history.index = write_idx;
    history.valid = true;

    result              = comp_data;
    result.raw_ssgi_tex = gtao_data.raw_ssgi_tex;
    return result;
}
