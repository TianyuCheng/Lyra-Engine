#include <Lyra/Utilities/Math.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Rendering/Passes/VignettePass.h>

using namespace lyra;

bool VignettePass::init(
    GPUDevice        dev,
    Compiler         compiler,
    GPUTextureFormat output_format,
    ShaderCache*     shader_cache,
    FileLoader*      file_loader)
{
    if (valid()) {
        if (cached_output_format == output_format) {
            return true;
        }
        destroy();
    }

    device               = dev;
    cached_output_format = output_format;

    // 1. reflect render layout from slang shader
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module         = "sys://Shaders/PostProcess/Vignette.slang";
    shader_desc.vertex_entry   = "vsmain";
    shader_desc.fragment_entry = "fsmain";

    // 2. create bilinear clamp sampler
    linear_sampler = execute([&]() {
        auto desc           = GPUSamplerDescriptor{};
        desc.label          = "vignette_linear_sampler";
        desc.min_filter     = GPUFilterMode::LINEAR;
        desc.mag_filter     = GPUFilterMode::LINEAR;
        desc.mipmap_filter  = GPUMipmapFilterMode::LINEAR;
        desc.address_mode_u = GPUAddressMode::CLAMP_TO_EDGE;
        desc.address_mode_v = GPUAddressMode::CLAMP_TO_EDGE;
        desc.address_mode_w = GPUAddressMode::CLAMP_TO_EDGE;
        return device.create_sampler(desc);
    });

    // 3. construct render pipeline via fluent builder
    pipeline = RenderPipelineBuilder(device, compiler, file_loader)
                   .with_shader_cache(shader_cache)
                   .with_shader(shader_desc)
                   .with_cull_mode(GPUCullMode::NONE)
                   .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                   .with_front_face(GPUFrontFace::CCW)
                   .without_depth_stencil()
                   .with_target(cached_output_format)
                   .with_label("vignette_pipeline")
                   .build();
    if (!pipeline.valid()) {
        return false;
    }

    return valid();
}

void VignettePass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    linear_sampler.destroy();
    pipeline.destroy();
    device = {};
}

VignetteData VignettePass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> input_color,
    GPUExtent2D                         extent,
    GPUTextureFormat                    format,
    const VignetteSettings&             settings,
    FrameGraphHandle<FrameGraphTexture> output_target)
{
    return builder.add_pass<VignetteData>(
        "VignettePass",
        [&](VignetteData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_input = pass_builder.sample(input_color);

            if (output_target.valid()) {
                data.color_output = pass_builder.render(output_target);
            } else {
                auto out_desc            = GPUTextureDescriptor{};
                out_desc.label           = "vignette_output_texture";
                out_desc.size.width      = extent.width;
                out_desc.size.height     = extent.height;
                out_desc.size.depth      = 1;
                out_desc.dimension       = GPUTextureDimension::x2D;
                out_desc.format          = format;
                out_desc.usage           = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::TEXTURE_BINDING;
                out_desc.mip_level_count = 1;

                data.color_output = pass_builder.create<FrameGraphTexture>(out_desc);
                data.color_output = pass_builder.render(data.color_output);
            }
        },
        [this, extent, settings](const VignetteData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !valid()) {
                return;
            }

            auto in_tex  = resources.get<FrameGraphTexture>(data.color_input);
            auto out_tex = resources.get<FrameGraphTexture>(data.color_output);
            if (!in_tex || !out_tex) {
                return;
            }

            Array<GPUBindGroupEntry, 2> entries{};
            entries[0].type    = GPUResourceType::TEXTURE;
            entries[0].binding = 0;
            entries[0].texture = in_tex->view;

            entries[1].type    = GPUResourceType::SAMPLER;
            entries[1].binding = 1;
            entries[1].sampler = linear_sampler;

            auto bg_desc    = GPUBindGroupDescriptor{};
            bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
            bg_desc.entries = entries;
            auto bg         = ctx->allocate(bg_desc);

            auto color_attachment        = GPURenderPassColorAttachment{};
            color_attachment.view        = out_tex->view;
            color_attachment.clear_value = GPUColor{0.0f, 0.0f, 0.0f, 1.0f};
            color_attachment.load_op     = GPULoadOp::CLEAR;
            color_attachment.store_op    = GPUStoreOp::STORE;

            auto desc              = GPURenderPassDescriptor{};
            desc.color_attachments = color_attachment;

            const float safe_h = extent.height > 0 ? static_cast<float>(extent.height) : 1.0f;
            const float aspect = static_cast<float>(extent.width) / safe_h;

            VignettePushConstants push{};
            push.color_intensity = Vector4(settings.color, settings.enabled ? settings.intensity : 0.0f);
            push.center          = settings.center;
            push.radius          = settings.radius;
            push.smoothness      = settings.smoothness;
            push.roundness       = settings.roundness;
            push.aspect          = aspect;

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
