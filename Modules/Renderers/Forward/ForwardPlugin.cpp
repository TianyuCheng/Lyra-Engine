#include "ForwardRenderer.h"
#include <Lyra/Rendering.hpp>

using namespace lyra;

static CString get_name()
{
    return "Forward/ForwardPlus Renderer";
}

static RendererRequirements get_requirements()
{
    return {};
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererCapabilityFlag::RASTERIZATION |
                                  RendererCapabilityFlag::COMPUTE_CULLING |
                                  RendererCapabilityFlag::MESH_SHADERS |
                                  RendererCapabilityFlag::POST_PROCESSING |
                                  RendererCapabilityFlag::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH |
                                  PrimitiveSupport::MESHLET |
                                  PrimitiveSupport::GAUSSIAN_SPLAT;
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
        if (!renderer->init(
                descriptor.device,
                descriptor.compiler,
                descriptor.system_textures,
                descriptor.color_format,
                descriptor.depth_format,
                descriptor.shader_cache,
                descriptor.file_loader,
                descriptor.system_samplers,
                descriptor.material_textures)) {
            return false;
        }
    }

    out_handle = RendererHandle(renderer.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        renderer->shutdown();
        delete renderer;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        renderer->resize(width, height);
    }
}

static void invalidate_shaders(RendererHandle handle, GUID model_id, ResourceRetire* retire)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        Optional<ShadingModelID> target = (model_id != 0) ? Optional<ShadingModelID>(model_id) : std::nullopt;
        renderer->invalidate_shaders(target, retire);
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        return renderer->configure(config);
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        return renderer->serialize();
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        renderer->draw_inspector();
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        renderer->get_statistics(out_stats);
    }
}

static RenderFrameOutputs build_frame(RendererHandle handle, const RenderFrameContext& ctx)
{
    if (auto renderer = handle.as_type<ForwardRenderer>()) {
        return renderer->render(ctx);
    }
    return {.color = ctx.color_target, .depth = ctx.depth_target};
}

namespace lyra::forward
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    RendererAPI create()
    {
        RendererAPI api{};
        api.get_name           = get_name;
        api.get_requirements   = get_requirements;
        api.get_capabilities   = get_capabilities;
        api.create_renderer    = create_renderer;
        api.delete_renderer    = delete_renderer;
        api.resize             = resize;
        api.invalidate_shaders = invalidate_shaders;
        api.configure          = configure;
        api.serialize          = serialize;
        api.inspect            = inspect;
        api.get_statistics     = get_statistics;
        api.build_frame        = build_frame;
        return api;
    }
} // namespace lyra::forward
