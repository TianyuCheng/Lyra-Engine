#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/TAAPass.h>

using namespace lyra;
using namespace lyra;

bool TAAPass::init(GPUDevice dev, Compiler compiler, ShaderCache* shader_cache)
{
    if (initialized) {
        return true;
    }

    device = dev;

    PipelineShaderDescriptor desc{};
    desc.module        = "sys://Shaders/PostProcess/TAA.slang";
    desc.compute_entry = "csmain";

    pipeline = ComputePipelineBuilder(device, compiler)
                   .with_shader_cache(shader_cache)
                   .with_shader(desc)
                   .with_label("taa_compute_pipeline")
                   .build();
    if (!pipeline.valid()) {
        return false;
    }

    auto sampler_desc           = GPUSamplerDescriptor{};
    sampler_desc.label          = "taa_linear_sampler";
    sampler_desc.mag_filter     = GPUFilterMode::LINEAR;
    sampler_desc.min_filter     = GPUFilterMode::LINEAR;
    sampler_desc.mipmap_filter  = GPUMipmapFilterMode::NEAREST;
    sampler_desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
    sampler_desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
    linear_sampler              = device.create_sampler(sampler_desc);

    initialized = pipeline.valid() && linear_sampler.valid();
    return initialized;
}

void TAAPass::destroy()
{
    if (!initialized) {
        return;
    }

    device.wait();
    for (uint i = 0; i < 2; ++i) {
        if (history_views[i].valid()) {
            history_views[i].destroy();
            history_views[i] = {};
        }
        if (history_textures[i].valid()) {
            history_textures[i].destroy();
            history_textures[i] = {};
        }
    }
    history_extent = {0, 0};
    history_index  = 0;
    history_valid  = false;

    if (linear_sampler.valid()) {
        linear_sampler.destroy();
        linear_sampler = {};
    }
    pipeline.destroy();
    initialized = false;
}

void TAAPass::reset_history()
{
    history_valid = false;
}

void TAAPass::ensure_history(GPUExtent2D extent)
{
    if (extent.width == 0 || extent.height == 0) {
        return;
    }

    if (history_extent.width == extent.width && history_extent.height == extent.height &&
        history_textures[0].valid() && history_textures[1].valid()) {
        return;
    }

    device.wait();
    for (uint i = 0; i < 2; ++i) {
        if (history_views[i].valid()) {
            history_views[i].destroy();
            history_views[i] = {};
        }
        if (history_textures[i].valid()) {
            history_textures[i].destroy();
            history_textures[i] = {};
        }
    }

    for (uint i = 0; i < 2; ++i) {
        auto tdesc            = GPUTextureDescriptor{};
        tdesc.label           = (i == 0) ? "taa_history_0" : "taa_history_1";
        tdesc.size            = {extent.width, extent.height, 1};
        tdesc.dimension       = GPUTextureDimension::x2D;
        tdesc.format          = GPUTextureFormat::RGBA16FLOAT;
        tdesc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_SRC | GPUTextureUsage::COPY_DST;
        tdesc.mip_level_count = 1;
        history_textures[i]   = device.create_texture(tdesc);
        history_views[i]      = history_textures[i].create_view();
    }

    auto cmd_desc  = GPUCommandBufferDescriptor{};
    cmd_desc.label = "taa_history_init_cmd";
    cmd_desc.queue = GPUQueueType::DEFAULT;
    auto cmdbuf    = device.create_command_buffer(cmd_desc);
    for (uint i = 0; i < 2; ++i) {
        if (history_textures[i].valid()) {
            cmdbuf.resource_barrier(state_transition(
                history_textures[i],
                undefined_texture_state(),
                shader_resource_texture_state(GPUBarrierSync::COMPUTE)));
        }
    }
    cmdbuf.submit();
    device.wait();

    history_extent = extent;
    history_index  = 0;
    history_valid  = false;
}

TAAData TAAPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> input_color,
    FrameGraphHandle<FrameGraphTexture> depth_buffer,
    FrameGraphHandle<FrameGraphTexture> motion_vectors,
    GPUExtent2D                         extent,
    const TAASettings&                  settings)
{
    TAAData result{};
    if (!initialized || !pipeline.valid() || !settings.enabled ||
        !input_color.valid() || !depth_buffer.valid() || !motion_vectors.valid() ||
        extent.width == 0 || extent.height == 0) {
        result.color_output = input_color;
        return result;
    }

    ensure_history(extent);
    if (!history_textures[0].valid() || !history_textures[1].valid()) {
        result.color_output = input_color;
        return result;
    }

    const uint read_idx   = history_index;
    const uint write_idx  = history_index ^ 1u;
    const bool prev_valid = history_valid;
    history_index         = write_idx;
    history_valid         = true;

    FrameGraphTexture imported_in{};
    imported_in.texture = history_textures[read_idx];
    imported_in.view    = history_views[read_idx];
    imported_in.format  = GPUTextureFormat::RGBA16FLOAT;
    auto hist_in_h      = builder.import(imported_in);

    FrameGraphTexture imported_out{};
    imported_out.texture = history_textures[write_idx];
    imported_out.view    = history_views[write_idx];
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
            entries[4].sampler = linear_sampler.handle;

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
