#ifndef LYRA_TESTLIB_HELPER_APP_H
#define LYRA_TESTLIB_HELPER_APP_H

#include "./render.h"
#include <Lyra/Rendering/ResourceRetire.h>
#include <Lyra/Rendering/SystemSamplers.h>
#include <Lyra/Rendering/SystemResources.h>

struct TestAppDescriptor
{
    CString       name           = "";
    bool          window         = false;
    uint          width          = 960;
    uint          height         = 480;
    RHIBackend    backend        = RHIBackend::VULKAN;
    RHIFlags      rhi_flags      = RHIFlag::DEBUG | RHIFlag::VALIDATION;
    CompileTarget compile_target = CompileTarget::AUTO;
    CompileFlags  compile_flags  = CompileFlag::DEBUG;

    Vector<GPUFeatureName> features = {};
};

struct TestApp
{
    explicit TestApp(const TestAppDescriptor& desc);
    virtual ~TestApp();

    virtual void render(const GPUSurfaceTexture& texture) = 0;
    virtual void update(const WindowInput& input) {}

    void run();
    void run_with_window();
    void run_without_window();
    void postprocessing(const GPUCommandBuffer& cmd, GPUTextureHandle backbuffer);
    void postprocessing_compute(const GPUCommandBuffer& cmd, GPUTextureHandle backbuffer);
    auto compile_shader(CString name, CString source, InitList<StringView> entries) -> ShaderAsset;
    auto get_backbuffer_format() const -> GPUTextureFormat;
    auto make_init_context(SystemResources* resources = nullptr) const -> RenderInitContext;
    auto make_renderer_descriptor() -> RendererDescriptor;

    // dispatch callbacks
    void on_update(const Window& window);
    void on_render(const Window&);
    void on_close(const Window&);

    TestAppDescriptor       desc;
    GPUSurface              swp;
    OwnedResource<Window>   win;
    OwnedResource<RHI>      rhi;
    GPUAdapter              adapter;
    GPUDevice               device;
    OwnedResource<Compiler> compiler;
    Own<ShaderCache>        cache;
    RenderTarget            render_target;
    GPUBindGroupHeap        bheap;
    FileLoader*             loader = nullptr;
    Own<FileLoader>         owned_loader;
    SystemTextures          system_textures;
    SystemSamplers          system_samplers;
    ResourceRetire          resource_retire;

    SystemResources get_system_resources() const { return {&system_textures, &system_samplers}; }
    bool            skipped     = false;
    String          skip_reason = "";
};

#endif // LYRA_TESTLIB_HELPER_APP_H
