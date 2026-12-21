#include <Lyra/Graphics/RHIAPI.h>

#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemTextures.h>
#include <Lyra/Rendering/Passes/TonemappingPass.h>

using namespace lyra;
using namespace lyra;

struct TonemapPushConstants
{
    float exposure          = 1.0f;
    uint  use_auto_exposure = 0;
    uint  _pad0             = 0;
    uint  _pad1             = 0;
};

static_assert(sizeof(TonemapPushConstants) == 16, "TonemapPushConstants must be 16 bytes");

bool TonemappingPass::init(const RenderInitContext& ctx, const TonemappingPassDesc& desc)
{
    if (!ctx.system_resources || !ctx.system_resources->valid()) {
        return false;
    }

    const SystemResources sys_res = *ctx.system_resources;

    if (valid()) {
        if (cached_output_format == desc.output_format &&
            cached_operator == desc.op &&
            cached_system_resources.textures == sys_res.textures &&
            cached_system_resources.samplers == sys_res.samplers) {
            return true;
        }
        destroy();
    }

    device                  = ctx.device;
    compiler                = ctx.compiler;
    cached_system_resources = sys_res;
    cached_shader_cache     = ctx.shader_cache;
    cached_file_loader      = ctx.file_loader;
    cached_output_format    = desc.output_format;
    cached_operator         = desc.op;

    static constexpr const char* ENTRY_POINTS[5] = {"fs_aces", "fs_reinhard", "fs_agx", "fs_uncharted2", "fs_none"};
    static constexpr const char* LABELS[5]       = {"tonemap_aces_pipeline", "tonemap_reinhard_pipeline", "tonemap_agx_pipeline", "tonemap_uncharted2_pipeline", "tonemap_none_pipeline"};
    const uint                   op_idx          = static_cast<uint>(desc.op) < 5u ? static_cast<uint>(desc.op) : 0u;

    PipelineShaderDescriptor shader_desc{};
    shader_desc.module         = "sys://Shaders/PostProcess/Tonemap.slang";
    shader_desc.vertex_entry   = "vsmain";
    shader_desc.fragment_entry = ENTRY_POINTS[op_idx];

    auto pipeline_res = RenderPipelineBuilder(device, compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(shader_desc)
                            .with_cull_mode(GPUCullMode::NONE)
                            .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                            .with_front_face(GPUFrontFace::CCW)
                            .without_depth_stencil()
                            .with_target(cached_output_format)
                            .with_label(LABELS[op_idx])
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    sampler               = cached_system_resources.samplers->get_linear_clamp();
    default_exposure_view = cached_system_resources.textures->get_white_view();

    return valid();
}

void TonemappingPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    default_exposure_view   = {};
    cached_system_resources = {};
    sampler                 = {};
    pipeline.destroy();

    device = {};
}

TonemappingData TonemappingPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> hdr_input,
    GPUExtent2D                         extent,
    FrameGraphHandle<FrameGraphTexture> exposure_input,
    const TonemappingSettings&          settings,
    GPUTextureFormat                    output_format,
    FrameGraphHandle<FrameGraphTexture> output_target)
{
    const auto requested_op = settings.get_operator();
    if (valid() && cached_system_resources.valid() && (cached_operator != requested_op || cached_output_format != output_format)) {
        if (device.valid()) {
            device.wait();
        }
        init({.device = device, .compiler = compiler, .system_resources = &cached_system_resources, .shader_cache = cached_shader_cache, .file_loader = cached_file_loader}, {.output_format = output_format, .op = requested_op});
    }

    return builder.add_pass<TonemappingData>(
        "TonemappingPass",
        [&](TonemappingData& data, FrameGraphPassBuilder& pass_builder) {
            data.hdr_input = pass_builder.sample(hdr_input);
            if (exposure_input.valid()) {
                data.exposure_input = pass_builder.sample(exposure_input);
            }

            if (output_target.valid()) {
                data.ldr_output = pass_builder.render(output_target);
                pass_builder.preserve();
            } else {
                auto ldr_desc        = GPUTextureDescriptor{};
                ldr_desc.label       = "tonemapped_ldr_buffer";
                ldr_desc.size.width  = extent.width;
                ldr_desc.size.height = extent.height;
                ldr_desc.size.depth  = 1;
                ldr_desc.dimension   = GPUTextureDimension::x2D;
                ldr_desc.format      = output_format;
                ldr_desc.usage       = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                data.ldr_output      = pass_builder.create<FrameGraphTexture>(ldr_desc);
                data.ldr_output      = pass_builder.render(data.ldr_output);
            }
        },
        [this, extent, settings](const TonemappingData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid()) {
                return;
            }

            auto hdr_tex = resources.get<FrameGraphTexture>(data.hdr_input);
            auto ldr_tex = resources.get<FrameGraphTexture>(data.ldr_output);
            if (!hdr_tex || !ldr_tex) {
                return;
            }

            GPUTextureViewHandle exposure_v = default_exposure_view;
            if (data.exposure_input.valid()) {
                if (auto e_tex = resources.get<FrameGraphTexture>(data.exposure_input)) {
                    exposure_v = e_tex->view;
                }
            }

            Array<GPUBindGroupEntry, 3> entries{};
            entries[0].type    = GPUResourceType::TEXTURE;
            entries[0].binding = 0;
            entries[0].texture = hdr_tex->view;

            entries[1].type    = GPUResourceType::SAMPLER;
            entries[1].binding = 1;
            entries[1].sampler = sampler;

            entries[2].type    = GPUResourceType::TEXTURE;
            entries[2].binding = 2;
            entries[2].texture = exposure_v;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = ldr_tex->view;
            color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
            color_attachment.load_op     = GPULoadOp::CLEAR;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto desc              = GPURenderPassDescriptor{};
            desc.color_attachments = color_attachment;

            TonemapPushConstants push{};
            push.exposure          = settings.exposure;
            push.use_auto_exposure = settings.use_auto_exposure ? 1 : 0;

            auto command = ctx->cmdlist;
            command.begin_render_pass(desc);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            command.set_scissor_rect(0, 0, extent.width, extent.height);
            command.set_pipeline(pipeline);
            command.set_bind_group(0, bg);
            command.set_immediates(0, push);
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });
}
