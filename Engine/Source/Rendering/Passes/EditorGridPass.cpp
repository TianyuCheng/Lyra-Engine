#include <Lyra/Utilities/Macros.h>
#include <Lyra/Rendering/ViewUniforms.h>
#include <Lyra/Rendering/Passes/EditorGridPass.h>

using namespace lyra;
using namespace lyra;

bool EditorGridPass::init(const RenderInitContext& ctx, const EditorGridPassDesc& desc)
{
    // check idempotency and handle format updates
    if (valid()) {
        if (cached_color_format == desc.color_format && cached_depth_format == desc.depth_format) {
            return true;
        }
        destroy();
    }

    this->device              = ctx.device;
    this->cached_color_format = desc.color_format;
    this->cached_depth_format = desc.depth_format;

    // compile shader program from engine shader asset
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module         = "sys://Shaders/Editor/Grid.slang";
    shader_desc.vertex_entry   = "vsmain";
    shader_desc.fragment_entry = "fsmain";

    auto pipeline_res = RenderPipelineBuilder(device, ctx.compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(shader_desc)
                            .with_cull_mode(GPUCullMode::NONE)
                            .with_topology(GPUPrimitiveTopology::TRIANGLE_LIST)
                            .with_front_face(GPUFrontFace::CCW)
                            .with_target(cached_color_format, BlendPreset::ALPHA)
                            .with_depth_stencil(cached_depth_format, false, GPUCompareFunction::LESS_EQUAL)
                            .with_label("editor_grid_pipeline")
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    return valid();
}

void EditorGridPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    pipeline.destroy();
    device = {};
}

EditorGridData EditorGridPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> color_target,
    FrameGraphHandle<FrameGraphTexture> depth_target,
    const RenderView&                   view,
    const EditorGridSettings&           settings)
{
    MAYBE_UNUSED(settings);

    return builder.add_pass<EditorGridData>(
        "EditorGridPass",
        [&](EditorGridData& data, FrameGraphPassBuilder& pass_builder) {
            data.color_output = pass_builder.render(color_target);
            data.depth_input  = pass_builder.read(depth_target);
        },
        [this, extent = view.render_extent](const EditorGridData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid()) {
                return;
            }

            auto color_tex = resources.get<FrameGraphTexture>(data.color_output);
            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_input);
            if (!color_tex || !depth_tex) {
                return;
            }

            // color attachment: load rendered scene color to blend grid over it
            auto color_attachment     = GPURenderPassColorAttachment{};
            color_attachment.view     = color_tex->view;
            color_attachment.load_op  = GPULoadOp::LOAD;
            color_attachment.store_op = GPUStoreOp::STORE;

            // depth attachment: load scene depth buffer for depth-testing against ground plane
            auto depth_attachment            = GPURenderPassDepthStencilAttachment{};
            depth_attachment.view            = depth_tex->view;
            depth_attachment.depth_load_op   = GPULoadOp::LOAD;
            depth_attachment.depth_store_op  = GPUStoreOp::STORE;
            depth_attachment.depth_read_only = true;

            auto render_pass                     = GPURenderPassDescriptor{};
            render_pass.color_attachments        = color_attachment;
            render_pass.depth_stencil_attachment = depth_attachment;

            auto command = ctx->cmdlist;
            command.begin_render_pass(render_pass);
            command.set_viewport(0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height));
            command.set_scissor_rect(0, 0, extent.width, extent.height);
            command.set_pipeline(pipeline);
            const auto& blayouts = pipeline.layout.bind_group_layouts;
            if (!blayouts.empty()) {
                if (!ctx->view_uniforms || !ctx->arena) {
                    command.end_render_pass();
                    return;
                }
                auto camera_bg = ctx->view_uniforms->bind_group(blayouts[0], *ctx->arena, ctx->device);
                if (!camera_bg.valid()) {
                    command.end_render_pass();
                    return;
                }
                command.set_bind_group(0, camera_bg);
            }
            command.draw(6, 1, 0, 0);
            command.end_render_pass();
        });
}
