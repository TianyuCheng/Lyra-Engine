#pragma once

#ifndef LYRA_MODULE_UISYSTEM_IMGUI_RENDERER_H
#define LYRA_MODULE_UISYSTEM_IMGUI_RENDERER_H

// imgui header(s)
#include <imgui.h>

#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/Graphics/RHIAPI.h>
#include <Lyra/Windowing/WSIAPI.h>
#include <Lyra/Windowing/WSITypes.h>
#include <Lyra/UISystem/Renderer/GUIAPI.h>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/Conversion.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra::imgui
{
    Logger get_logger();

    struct ImGuiTexture
    {
        GPUBindGroup   bindgroup;
        GPUTexture     texture;
        GPUTextureView view;

        bool valid() const { return texture.valid() || view.valid(); }
    };

    struct ImGuiWindowContext
    {
        WindowHandle     window;
        ImGuiContext*    context = nullptr;
        WindowInputQuery events;
    };

    struct ImGuiPipelineData;
    struct ImGuiRendererData;
    struct ImGuiViewportData
    {
        ImGuiPipelineData* pipeline = nullptr;
        ImGuiRendererData* renderer = nullptr;
        GPUSurfaceHandle   surface;
        WindowHandle       window;
        bool               owned;
    };

    struct ImGuiPlatformData
    {
        WindowHandle               primary_window;
        ImGuiContext*              context           = nullptr;
        float                      elapsed           = 0.0f;
        Vector<ImGuiWindowContext> window_contexts   = {};
        Vector<ImGuiViewportData*> garbage_viewports = {};
    };

    struct ImGuiTextureDeleter
    {
        // deferred deletion, only reset the handles
        void operator()(ImGuiTexture* texture)
        {
            texture->texture.handle.reset();
            texture->view.handle.reset();
        }
    };

    using ImGuiTextureManager = Slotmap<ImGuiTexture, ImGuiTextureDeleter>;

    struct ImGuiGarbageBuffer
    {
        GPUBuffer object;
        uint      unused = 0;

        bool should_remove(uint threshold) { return unused++ >= threshold; }
    };

    struct ImGuiGarbageTexture
    {
        ImGuiTextureManager::handle texid;
        ImGuiTexture                object;
        uint                        unused = 0;

        bool should_remove(uint threshold) { return unused++ >= threshold; }
    };

    using ImGuiGarbageBuffers  = Vector<ImGuiGarbageBuffer>;
    using ImGuiGarbageTextures = Vector<ImGuiGarbageTexture>;

    struct ImGuiPipelineData
    {
        GPURenderPipeline                pipeline;
        GPUPipelineLayout                playout;
        Vector<GPUBindGroupLayoutHandle> blayouts;
        GPUShaderModule                  vshader;
        GPUShaderModule                  fshader;
        uint                             frame_count = 3;
        uint                             frame_index = 0;
    };

    struct ImGuiRendererData
    {
        Vector<GPUBuffer>    vbuffers;
        Vector<GPUBuffer>    ibuffers;
        GPUBindGroupHeap     heap;
        GPUSampler           sampler;
        ImGuiTextureManager  textures;
        ImGuiGarbageBuffers  garbage_buffers;
        ImGuiGarbageTextures garbage_textures;
    };

    struct ImGuiRenderer
    {
    public:
        explicit ImGuiRenderer(const GUIDescriptor& descriptor);

        void init(const GUIDescriptor& descriptor);
        void reset();
        void prepare(GPUCommandBuffer cmdbuffer);
        void render(GPUCommandBuffer cmdbuffer, GPUTextureViewHandle backbuffer);
        void update();
        void resize();
        void destroy();
        void new_frame();
        void end_frame();

        auto create_texture(GPUTextureHandle texture, GPUTextureViewHandle view) -> GUITextureHandle;
        void delete_texture(GUITextureHandle texid);

        void begin_render_pass(GPUCommandBuffer cmdbuffer, GPUTextureViewHandle backbuffer, GPULoadOp load_op = GPULoadOp::CLEAR) const;
        void end_render_pass(GPUCommandBuffer cmdbuffer) const;

        // imgui context is initialized inside engine DLLs.
        // user application needs the same context in order to use ImGui.
        auto context() const -> ImGuiContext*;

    private:
        void init_imgui_setup(const GUIDescriptor& descriptor);
        void init_config_flags(const GUIDescriptor& descriptor);
        void init_backend_flags(const GUIDescriptor& descriptor);
        void init_platform_data(const GUIDescriptor& descriptor);
        void init_pipeline_data(const GUIDescriptor& descriptor);
        void init_renderer_data(const GUIDescriptor& descriptor);
        void init_viewport_data(const GUIDescriptor& descriptor);
        void init_dummy_texture();
        void init_imgui_font(float font_size);

        void setup_render_state(GPUCommandBuffer cmdbuffer, ImDrawData* draw_data, int width, int height);

        void update_key_state(ImGuiIO& io, const ImGuiWindowContext& ctx);
        void update_mouse_state(ImGuiIO& io, const ImGuiWindowContext& ctx);
        void update_viewport_state(ImGuiIO& io, const ImGuiWindowContext& ctx);
        void update_monitor_state();

        GUIDescriptor          descriptor    = {};
        ImGuiContext*          imgui_context = nullptr;
        Own<ImGuiPlatformData> platform_data = nullptr;
        Own<ImGuiPipelineData> pipeline_data = nullptr;
        Own<ImGuiRendererData> renderer_data = nullptr;
        Vector<MonitorInfo>    monitors;
    };

} // namespace lyra::imgui

#endif // LYRA_LIBRARY_RENDER_GUI_RENDERER_H
