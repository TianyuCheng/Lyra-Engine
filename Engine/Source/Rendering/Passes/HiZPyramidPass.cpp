#include <Lyra/Rendering/Passes/HiZPyramidPass.h>

using namespace lyra;
using namespace lyra;

bool HiZPyramidPass::init(const RenderInitContext& ctx)
{
    if (valid()) {
        return true;
    }

    device = ctx.device;

    // compile and reflect compute shader from sys://Shaders/GPUDriven/HiZ.slang
    PipelineShaderDescriptor shader_desc{};
    shader_desc.module        = "sys://Shaders/GPUDriven/HiZ.slang";
    shader_desc.compute_entry = "csmain";

    auto pipeline_res = ComputePipelineBuilder(device, ctx.compiler, ctx.file_loader)
                            .with_shader_cache(ctx.shader_cache)
                            .with_shader(shader_desc)
                            .with_label("hiz_pyramid_pipeline")
                            .build();
    if (!pipeline_res) {
        spdlog::error("{}", pipeline_res.error());
        return false;
    }
    pipeline = std::move(*pipeline_res);

    return valid();
}

void HiZPyramidPass::destroy()
{
    if (!device.valid()) {
        return;
    }

    device.wait();

    for (auto& view : cached_mip_views) {
        if (view.valid()) {
            view.destroy();
        }
    }
    cached_mip_views.clear();
    cached_hiz_texture = {};

    pipeline.destroy();
    device = {};
}

HiZPyramidData HiZPyramidPass::add(
    FrameGraphBuilder&                  builder,
    FrameGraphHandle<FrameGraphTexture> depth_texture,
    GPUExtent2D                         depth_extent)
{
    return builder.add_pass<HiZPyramidData>(
        "HiZPyramidPass",
        [&](HiZPyramidData& data, FrameGraphPassBuilder& pass_builder) {
            data.depth_input = pass_builder.sample(depth_texture);

            // allocate mip-mapped single-channel R32FLOAT texture for hierarchical Z
            uint width  = std::max(1u, depth_extent.width / 2);
            uint height = std::max(1u, depth_extent.height / 2);
            uint mips   = static_cast<uint>(std::floor(std::log2(std::max(width, height)))) + 1;

            auto hiz_desc            = GPUTextureDescriptor{};
            hiz_desc.label           = "hiz_depth_pyramid";
            hiz_desc.size.width      = width;
            hiz_desc.size.height     = height;
            hiz_desc.size.depth      = 1;
            hiz_desc.dimension       = GPUTextureDimension::x2D;
            hiz_desc.format          = GPUTextureFormat::R32FLOAT;
            hiz_desc.usage           = GPUTextureUsage::STORAGE_BINDING | GPUTextureUsage::TEXTURE_BINDING | GPUTextureUsage::COPY_SRC;
            hiz_desc.mip_level_count = mips;

            data.hiz_texture = pass_builder.create<FrameGraphTexture>(hiz_desc);
            data.hiz_texture = pass_builder.write(data.hiz_texture);
        },
        [this, depth_extent](const HiZPyramidData& data, FrameGraphResources& resources, FrameGraphContext* ctx) {
            if (!ctx || !ctx->cmdlist.handle.valid() || !pipeline.valid() || pipeline.layout.bind_group_layouts.empty()) {
                return;
            }

            auto depth_tex = resources.get<FrameGraphTexture>(data.depth_input);
            auto hiz_tex   = resources.get<FrameGraphTexture>(data.hiz_texture);
            if (!depth_tex || !hiz_tex) {
                return;
            }

            uint dst_w = std::max(1u, depth_extent.width / 2);
            uint dst_h = std::max(1u, depth_extent.height / 2);
            uint mips  = static_cast<uint>(std::floor(std::log2(std::max(dst_w, dst_h)))) + 1;

            if (cached_hiz_texture != hiz_tex->texture || cached_mip_views.size() != mips) {
                for (auto& view : cached_mip_views) {
                    if (view.valid()) {
                        view.destroy();
                    }
                }
                cached_mip_views.clear();
                cached_hiz_texture = hiz_tex->texture;

                GPUTexture hiz_gpu_tex{};
                hiz_gpu_tex.handle = hiz_tex->texture;

                for (uint mip = 0; mip < mips; ++mip) {
                    GPUTextureViewDescriptor vdesc{};
                    vdesc.format          = GPUTextureFormat::R32FLOAT;
                    vdesc.dimension       = GPUTextureViewDimension::x2D;
                    vdesc.aspect          = GPUTextureAspect::COLOR;
                    vdesc.base_mip_level  = mip;
                    vdesc.mip_level_count = 1;
                    cached_mip_views.push_back(hiz_gpu_tex.create_view(vdesc));
                }
            }

            auto command = ctx->cmdlist;
            command.set_pipeline(pipeline);

            uint src_w = depth_extent.width;
            uint src_h = depth_extent.height;

            for (uint mip = 0; mip < mips; ++mip) {
                uint cur_dst_w = std::max(1u, dst_w >> mip);
                uint cur_dst_h = std::max(1u, dst_h >> mip);

                GPUTextureViewHandle src_view = (mip == 0) ? depth_tex->view : cached_mip_views[mip - 1].handle;
                GPUTextureViewHandle dst_view = cached_mip_views[mip].handle;

                Array<GPUBindGroupEntry, 2> entries{};
                entries[0].type    = GPUResourceType::TEXTURE;
                entries[0].binding = 0;
                entries[0].texture = src_view;

                entries[1].type    = GPUResourceType::STORAGE_TEXTURE;
                entries[1].binding = 1;
                entries[1].texture = dst_view;

                auto bg_desc    = GPUBindGroupDescriptor{};
                bg_desc.layout  = pipeline.layout.get_bind_group_layout(0);
                bg_desc.entries = entries;
                auto bg         = ctx->allocate(bg_desc);

                HiZPushConstants push{};
                push.src_width    = src_w;
                push.src_height   = src_h;
                push.dst_width    = cur_dst_w;
                push.dst_height   = cur_dst_h;
                push.is_reverse_z = 0;

                command.set_bind_group(0, bg);
                command.set_immediates(0, push);
                command.dispatch_workgroups((cur_dst_w + 7) / 8, (cur_dst_h + 7) / 8, 1);

                if (mip + 1 < mips) {
                    command.resource_barrier(state_transition(
                        hiz_tex->texture,
                        unordered_access_texture_state(GPUBarrierSync::COMPUTE),
                        shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                        0,
                        1,
                        mip,
                        1));
                }

                src_w = cur_dst_w;
                src_h = cur_dst_h;
            }

            if (mips > 1) {
                command.resource_barrier(state_transition(
                    hiz_tex->texture,
                    shader_resource_texture_state(GPUBarrierSync::COMPUTE),
                    unordered_access_texture_state(GPUBarrierSync::COMPUTE),
                    0,
                    1,
                    0,
                    mips - 1));
            }
        });
}
