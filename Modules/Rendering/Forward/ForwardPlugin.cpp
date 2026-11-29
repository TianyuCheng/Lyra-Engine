#include "ForwardRenderer.h"
#include <Lyra/Rendering/RendererAPI.h>

using namespace lyra;

static CString get_name()
{
    return "Forward/ForwardPlus Renderer";
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererFeature::RASTERIZATION | RendererFeature::POST_PROCESSING | RendererFeature::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    caps.max_samples_per_pixel  = 1;
    caps.supports_hdr           = true;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto renderer = std::make_unique<ForwardRenderer>();
    if (RHI::api() && descriptor.compiler.handle.valid()) {
        if (!renderer->init(descriptor.device, descriptor.compiler, descriptor.color_format, descriptor.depth_format)) {
            return false;
        }
    }

    out_handle = RendererHandle(renderer.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        renderer->shutdown();
        delete renderer;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        renderer->resize(width, height);
    }
}

static bool set_config_toml(RendererHandle handle, CString toml_str)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        return renderer->set_config_toml(toml_str);
    }
    return false;
}

static void draw_inspector(RendererHandle handle)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        renderer->draw_inspector();
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        renderer->get_statistics(out_stats);
    }
}

static FrameGraph::TextureHandle render(RendererHandle handle, const RenderFrameContext& ctx)
{
    if (auto* renderer = handle.as_type<ForwardRenderer>()) {
        return renderer->render(ctx);
    }
    return ctx.color_target;
}

LYRA_EXPORT void prepare()
{
}

LYRA_EXPORT void cleanup()
{
}

LYRA_EXPORT RendererAPI create()
{
    RendererAPI api{};
    api.get_name          = get_name;
    api.get_capabilities  = get_capabilities;
    api.create_renderer   = create_renderer;
    api.delete_renderer   = delete_renderer;
    api.resize            = resize;
    api.set_config_toml   = set_config_toml;
    api.draw_inspector    = draw_inspector;
    api.get_statistics    = get_statistics;
    api.render            = render;
    return api;
}
