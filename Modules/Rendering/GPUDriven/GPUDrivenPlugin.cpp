#include <Lyra/Rendering/RendererAPI.h>
#include <Lyra/Rendering/FrameGraph.h>
#include <Lyra/Rendering/Passes/Pass.h>
#include <Lyra/Rendering/ShadingBuffers.h>
#include <Lyra/Utilities/Logger.h>
#include "GPUDrivenSettings.h"

using namespace lyra;

struct GPUDrivenRendererInstance
{
    RendererDescriptor descriptor;
    GPUDrivenSettings  settings;
    RendererStats      stats;
    uint               meshlets_rendered = 0;

    // GPU-driven pipeline state
    GPUDevice          device;
    GPUComputePipeline cull_pipeline;
    GPURenderPipeline  meshlet_pipeline;
    GPUPipelineLayout  pipeline_layout;

    // GPU buffers
    GPUBuffer instance_buffer;
    GPUBuffer indirect_draw_buffer;

    // Hi-Z occlusion pyramid
    GPUTexture     hiz_texture;
    GPUTextureView hiz_view;
};

static CString get_name()
{
    return "GPU Driven Renderer";
}

static RendererCapabilities get_capabilities()
{
    RendererCapabilities caps{};
    caps.features               = RendererFeature::RASTERIZATION |
                                  RendererFeature::COMPUTE_CULLING |
                                  RendererFeature::MESH_SHADERS |
                                  RendererFeature::POST_PROCESSING |
                                  RendererFeature::DEBUG_VISUALIZATION;
    caps.supported_primitives   = PrimitiveSupport::MESH |
                                  PrimitiveSupport::MESHLET |
                                  PrimitiveSupport::SDF;
    caps.max_directional_lights = 4;
    caps.max_local_lights       = 4096;
    return caps;
}

static bool create_renderer(RendererHandle& out_handle, const RendererDescriptor& descriptor)
{
    auto instance        = std::make_unique<GPUDrivenRendererInstance>();
    instance->descriptor = descriptor;
    instance->device     = descriptor.device;

    // TODO: 1. Compile GPU compute culling shader (sys://shaders/GPUDriven/Culling.slang)
    // TODO: 2. Compile meshlet task and mesh shader rasterization pipeline
    // TODO: 3. Allocate persistent GPU instance buffer and indirect draw command buffer
    // TODO: 4. Allocate camera uniform buffer and bindless descriptor heap

    out_handle = RendererHandle(instance.release());
    return true;
}

static void delete_renderer(RendererHandle handle)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        // TODO: clean up allocated GPU buffers, pipelines, and Hi-Z textures
        if (ptr->instance_buffer.valid()) ptr->instance_buffer.destroy();
        if (ptr->indirect_draw_buffer.valid()) ptr->indirect_draw_buffer.destroy();
        if (ptr->hiz_texture.valid()) ptr->hiz_texture.destroy();
        if (ptr->hiz_view.valid()) ptr->hiz_view.destroy();
        if (ptr->meshlet_pipeline.valid()) ptr->meshlet_pipeline.destroy();
        if (ptr->cull_pipeline.valid()) ptr->cull_pipeline.destroy();
        if (ptr->pipeline_layout.valid()) ptr->pipeline_layout.destroy();
        delete ptr;
    }
}

static void resize(RendererHandle handle, uint width, uint height)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->descriptor.initial_extent = {width, height};
        // TODO: reallocate Hi-Z depth pyramid matching the new viewport extent
    }
}

static bool set_config_toml(RendererHandle handle, CString toml_str)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        if (!toml_str) return false;
        try {
            auto parsed = toml::parse(toml_str);
            ptr->settings.from_toml(parsed);
            return true;
        } catch (...) {
            return false;
        }
    }
    return false;
}

static void draw_inspector(RendererHandle handle)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        ptr->settings.draw_inspector();
        ui::section("Telemetry", LYRA_ICON_INFO, [&]() {
            ui::properties([&]() {
                ui::integer("Primitives Rendered", (int&)ptr->stats.primitives_count);
                ui::integer("Meshlets Rendered", (int&)ptr->meshlets_rendered);
            });
        });
    }
}

static void get_statistics(RendererHandle handle, RendererStats& out_stats)
{
    if (auto ptr = handle.as_type<GPUDrivenRendererInstance>()) {
        out_stats = ptr->stats;
    }
}

static FrameGraph::TextureHandle render(
    RendererHandle            handle,
    const RenderFrameContext& ctx)
{
    auto renderer = handle.as_type<GPUDrivenRendererInstance>();
    if (!renderer) {
        return ctx.color_target;
    }

    GPUExtent2D extent = (ctx.render_extent.width > 0 && ctx.render_extent.height > 0)
                             ? ctx.render_extent
                             : ctx.display_extent;

    if (!ctx.color_target.valid() || extent.width == 0 || extent.height == 0) {
        return ctx.color_target;
    }

    // TODO: 1. Upload camera view & projection uniforms to camera_uniform_buffer
    // TODO: 2. Upload per-instance transform, bounding sphere, and material IDs to instance_buffer
    // TODO: 3. Dispatch compute culling pass (frustum culling + Hi-Z two-phase occlusion culling)
    // TODO: 4. Reset and generate indirect draw arguments via compute shader
    // TODO: 5. Execute indirect draw calls or meshlet task/mesh shader dispatches
    // TODO: 6. Support user custom material shading by indexing bindless material property arrays
    // TODO: 7. Post-processing and tonemapping pass resolve to target backbuffer

    uint triangles = 0;
    for (const auto& mesh : ctx.scene.meshes) {
        triangles += mesh.index_count / 3;
    }

    renderer->meshlets_rendered      = static_cast<uint>(ctx.scene.meshlets.size());
    renderer->stats.primitives_count = triangles;

    if (ctx.outputs && ctx.depth_target.valid()) {
        ctx.outputs->depth = ctx.depth_target;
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
    api.get_name         = get_name;
    api.get_capabilities = get_capabilities;
    api.create_renderer  = create_renderer;
    api.delete_renderer  = delete_renderer;
    api.resize           = resize;
    api.set_config_toml  = set_config_toml;
    api.draw_inspector   = draw_inspector;
    api.get_statistics   = get_statistics;
    api.render           = render;
    return api;
}
