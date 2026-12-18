#include <Lyra/Rendering.hpp>

using namespace lyra;

void GPUDrivenFeature::bind(RenderFeatureSet& features)
{
    features.bind<RenderEvent::OPAQUE, &GPUDrivenFeature::execute>(*this);
}

bool GPUDrivenFeature::init(const RenderInitContext& ctx)
{
    return renderer.init(ctx, {.color_format = color_format, .depth_format = depth_format});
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

void GPUDrivenFeature::set_output_mode(GPUDrivenOutputMode mode)
{
    renderer.set_output_mode(mode);
}

void GPUDrivenFeature::get_statistics(RendererStats& out_stats) const
{
    renderer.get_statistics(out_stats);
}

bool GPUDrivenFeature::valid() const
{
    return renderer.is_initialized();
}
