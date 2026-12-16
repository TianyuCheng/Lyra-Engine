#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/TAAPass.h>
#include <Lyra/Rendering/SystemSamplers.h>

using namespace lyra;
using namespace lyra;

bool TAAPass::init(const RenderInitContext& ctx)
{
    if (!ctx.system_resources || !ctx.system_resources->valid()) {
        return false;
    }

    if (valid()) {
        return true;
    }

    device = ctx.device;

    PipelineShaderDescriptor desc{};
    desc.module        = "sys://Shaders/PostProcess/TAA.slang";
    desc.compute_entry = "csmain";

    auto pipeline_res = ComputePipelineBuilder(device, ctx.compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(desc)
                            .with_label("taa_compute_pipeline")
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    linear_sampler = ctx.system_resources->samplers->get_linear_clamp();

    return valid() && linear_sampler.valid();
}

void TAAPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();
    view_histories.clear([this](TAAHistory& history) {
        retire_history(history, nullptr);
    });

    if (linear_sampler.valid()) {
        linear_sampler = {};
    }
    pipeline.destroy();
    device = {};
}

void TAAPass::reset_history()
{
    view_histories.for_each([](RenderViewID, PerViewResourceMap<TAAHistory>::Entry& entry) {
        entry.resource.valid = false;
    });
}

void TAAPass::reset_history(RenderViewID view_id)
{
    if (auto history = view_histories.find(view_id)) {
        history->valid = false;
    }
}

void TAAPass::gc_histories(ulong max_unused_frames, ResourceRetire* retire)
{
    view_histories.gc(max_unused_frames, [this, retire](TAAHistory& history) {
        retire_history(history, retire);
    });
}

void TAAPass::retire_history(TAAHistory& history, ResourceRetire* retire)
{
    if (retire != nullptr) {
        for (uint i = 0; i < 2; ++i) {
            if (history.views[i].valid()) {
                retire->retire(history.views[i]);
                history.views[i] = {};
            }
            if (history.textures[i].valid()) {
                retire->retire(history.textures[i]);
                history.textures[i] = {};
            }
        }
    } else {
        if (device.valid()) {
            device.wait();
        }
        for (uint i = 0; i < 2; ++i) {
            if (history.views[i].valid()) {
                history.views[i].destroy();
                history.views[i] = {};
            }
            if (history.textures[i].valid()) {
                history.textures[i].destroy();
                history.textures[i] = {};
            }
        }
    }
    history.index = 0;
    history.valid = false;
}

TAAPass::TAAHistory TAAPass::create_history(GPUExtent2D extent)
{
    TAAHistory history{};
    if (extent.width == 0 || extent.height == 0 || !device.valid()) {
        return history;
    }

    for (uint i = 0; i < 2; ++i) {
        auto tdesc            = GPUTextureDescriptor{};
        tdesc.label           = (i == 0) ? "taa_history_0" : "taa_history_1";
        tdesc.size            = {extent.width, extent.height, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
        tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_SRC | GPUTextureUsage::COPY_DST;
        tdesc.mip_level_count = 1;
        history.textures[i]   = device.create_texture(tdesc);
        history.views[i]      = history.textures[i].create_view();
    }

    auto cmd_desc  = GPUCommandBufferDescriptor{};
    cmd_desc.label = "taa_history_init_cmd";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);
    for (uint i = 0; i < 2; ++i) {
        if (history.textures[i].valid()) {
            cmdbuf.resource_barrier(state_transition(
                history.textures[i],
                undefined_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        }
    }
    cmdbuf.submit();
    device.wait();

    history.index = 0;
    history.valid = false;
    return history;
}

TAAData TAAPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> input_color,
    FrameGraphHandle<FrameGraphTexture> depth_buffer,
    FrameGraphHandle<FrameGraphTexture> motion_vectors,
    GPUExtent2D                         extent,
    const TAASettings&                  settings,
    RenderViewID                        view_id,
    ResourceRetire*                     retire)
{
    TAAData result{};
    if (!valid() || !settings.enabled ||
        !input_color.valid() || !depth_buffer.valid() || !motion_vectors.valid() ||
        extent.width == 0 || extent.height == 0) {
        result.color_output = input_color;
        return result;
    }

    auto& entry = view_histories.get_or_create(
        view_id,
        extent,
        [this](GPUExtent2D ext) {
            return create_history(ext);
        },
        [this, retire](TAAHistory& old) {
            retire_history(old, retire);
        });

    auto& history = entry.resource;
    if (!history.textures[0].valid() || !history.textures[1].valid()) {
        result.color_output = input_color;
        return result;
    }

    const uint read_idx   = history.index;
    const uint write_idx  = history.index ^ 1u;
    const bool prev_valid = history.valid;
    history.index         = write_idx;
    history.valid         = true;

    FrameGraphTexture imported_in{};
    imported_in.texture = history.textures[read_idx];
    imported_in.view    = history.views[read_idx];
    imported_in.format  = GPUTextureFormat::RGBA16FLOAT;
    auto hist_in_h      = builder.import(imported_in);

    FrameGraphTexture imported_out{};
    imported_out.texture = history.textures[write_idx];
    imported_out.view    = history.views[write_idx];
    imported_out.format  = GPUTextureFormat::RGBA16FLOAT;
    auto hist_out_h      = builder.import(imported_out);

    result = builder.add_pass<TAAData>(
        "TAA_Resolve",
        [input_color, depth_buffer, motion_vectors, hist_in_h, hist_out_h](TAAData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_input   = pass_builder.sample(input_color);
            data.depth_input   = pass_builder.sample(depth_buffer);
            data.motion_input  = pass_builder.sample(motion_vectors);
            data.history_input = pass_builder.sample(hist_in_h);
            data.color_output  = pass_builder.write(hist_out_h);
        },
        [this, extent, settings, prev_valid](const TAAData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid()) {
                return;
            }

            auto curr_tex   = resources.get<FrameGraphTexture>(data.color_input);
            auto depth_tex  = resources.get<FrameGraphTexture>(data.depth_input);
            auto motion_tex = resources.get<FrameGraphTexture>(data.motion_input);
            auto hist_tex   = resources.get<FrameGraphTexture>(data.history_input);
            auto out_tex    = resources.get<FrameGraphTexture>(data.color_output);
            if (!curr_tex || !depth_tex || !motion_tex || !hist_tex || !out_tex) {
                return;
            }

            TAAPushConstants push{};
            push.inv_screen_size = Vector2(1.0f / static_cast<float>(extent.width), 1.0f / static_cast<float>(extent.height));
            push.screen_width    = extent.width;
            push.screen_height   = extent.height;
            push.blend_factor    = settings.blend_factor;
            push.variance_gamma  = settings.variance_gamma;
            push.history_valid   = prev_valid ? 1u : 0u;

            Array<GPUBindGroupEntry, 6> entries{};
            entries[0].type    = GPUResourceType::TEXTURE;
            entries[0].binding = 0;
            entries[0].texture = curr_tex->view;

            entries[1].type    = GPUResourceType::TEXTURE;
            entries[1].binding = 1;
            entries[1].texture = hist_tex->view;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = motion_tex->view;

            entries[3].type    = GPUResourceType::TEXTURE;
            entries[3].binding = 3;
            entries[3].texture = depth_tex->view;

            entries[4].type    = GPUResourceType::SAMPLER;
            entries[4].binding = 4;
            entries[4].sampler = linear_sampler;

            entries[5].type    = GPUResourceType::STORAGE_TEXTURE;
            entries[5].binding = 5;
            entries[5].texture = out_tex->view;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto cmd = ctx->cmdlist;
            cmd.set_pipeline(pipeline);
            cmd.set_bind_group(0, bg);
            cmd.set_immediates(0, push);
            cmd.dispatch_workgroups((extent.width + 7u) / 8u, (extent.height + 7u) / 8u, 1u);
        });

    return result;
}
