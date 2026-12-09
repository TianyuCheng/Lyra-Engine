#include <Lyra/Rendering/Features/GPUDrivenFeature.h>

using namespace lyra;

void GPUDrivenFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE, &GPUDrivenFeature::execute>(*this);
}

bool GPUDrivenFeature::init(GPUDevice device, Compiler compiler, ShaderCache* shader_cache, FileLoader* file_loader)
{
    return renderer.init(device, compiler, color_format, depth_format, shader_cache, file_loader);
}

void GPUDrivenFeature::shutdown()
{
    renderer.shutdown();
}

void GPUDrivenFeature::resize(uint width, uint height)
{
    renderer.resize(width, height);
}

void GPUDrivenFeature::inspect()
{
    renderer.draw_inspector();
}

bool GPUDrivenFeature::configure(const TOML& config)
{
    return renderer.configure(config);
}

TOML GPUDrivenFeature::serialize() const
{
    return renderer.serialize();
}

void GPUDrivenFeature::execute(const RenderFrameContext& ctx)
{
    if (!enabled) {
        return;
    }
    renderer.execute_opaque(ctx);
}

void GPUDrivenFeature::set_formats(GPUTextureFormat color_fmt, GPUTextureFormat depth_fmt)
{
    color_format = color_fmt;
    depth_format = depth_fmt;
}

void GPUDrivenFeature::get_statistics(RendererStats& out_stats) const
{
    renderer.get_statistics(out_stats);
}

bool GPUDrivenFeature::valid() const
{
    return renderer.is_initialized();
}
