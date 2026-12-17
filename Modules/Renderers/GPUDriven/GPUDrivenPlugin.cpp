#include <Lyra/Graphics.hpp>
#include <Lyra/Rendering.hpp>

using namespace lyra;

static CString get_name()
{
    return "GPU Driven Renderer";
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
                                  PrimitiveSupport::SDF |
                                  PrimitiveSupport::GAUSSIAN_SPLAT;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto renderer = std::make_unique<GPUDrivenRenderer>();
    renderer->set_descriptor(descriptor);

    if (descriptor.device.valid() && descriptor.compiler.handle.valid()) {
        const auto& sys_res = descriptor.get_system_resources();
        renderer->init(
            {
                .device           = descriptor.device,
                .compiler         = descriptor.compiler,
                .system_resources = &sys_res,
                .shader_cache     = descriptor.shader_cache,
                .file_loader      = descriptor.file_loader,
            },
            {
                .color_format = descriptor.color_format,
                .depth_format = descriptor.depth_format,
            });
    }

    out_handle = RendererHandle(renderer.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        renderer->shutdown();
        delete renderer;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        renderer->resize(width, height);
    }
}

static bool configure(RendererHandle handle, const TOML& config)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        return renderer->configure(config);
    }
    return false;
}

static TOML serialize(RendererHandle handle)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        return renderer->serialize();
    }
    return {};
}

static void inspect(RendererHandle handle)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        renderer->draw_inspector();
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        renderer->get_statistics(out_stats);
    }
}

static FrameGraph::TextureHandle render(RendererHandle handle, const RenderFrameContext& ctx)
{
    if (auto renderer = handle.as_type<GPUDrivenRenderer>()) {
        return renderer->render(ctx);
    }
    return ctx.color_target;
}

namespace lyra::gpudriven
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
        api.get_name         = get_name;
        api.get_capabilities = get_capabilities;
        api.create_renderer  = create_renderer;
        api.delete_renderer  = delete_renderer;
        api.resize           = resize;
        api.configure        = configure;
        api.serialize        = serialize;
        api.inspect          = inspect;
        api.get_statistics   = get_statistics;
        api.render           = render;
        return api;
    }
} // namespace lyra::gpudriven
