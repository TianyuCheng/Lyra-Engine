#include <algorithm>

#include <Lyra/Windowing/WSIAPI.h>
#include <Lyra/Graphics/RHITypes.h>
#include <Lyra/Windowing/WSITypes.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Graphics/RHIHeadlessOverlay.h>

using namespace lyra;

static constexpr uint MAX_RHI_SLOTS = 16;

struct HeadlessSurface
{
    struct Frame
    {
        GPUTexture     texture;
        GPUTextureView view;
        GPUFence       fence;
        bool           in_flight = false;

        void destroy()
        {
            if (fence.valid()) {
                fence.destroy();
            }
            if (view.valid()) {
                view.destroy();
            }
            if (texture.valid()) {
                texture.destroy();
            }
            in_flight = false;
        }
    };

    GPUDevice            device              = {};
    GPUSurfaceDescriptor desc                = {};
    GPUExtent2D          extent              = {};
    GPUTextureFormat     format              = GPUTextureFormat::BGRA8UNORM;
    uint                 current_frame_index = 0;
    bool                 acquired            = false;
    Vector<Frame>        frames              = {};

    GPUExtent2D query_extent() const
    {
        uint  width     = 1280;
        uint  height    = 720;
        float fb_xscale = 1.0f;
        float fb_yscale = 1.0f;

        if (desc.window.valid() && Window::api() != nullptr) {
            if (Window::api()->get_window_size) {
                Window::api()->get_window_size(desc.window, width, height);
            }
            if (Window::api()->get_framebuffer_scale) {
                Window::api()->get_framebuffer_scale(desc.window, fb_xscale, fb_yscale);
            }
        }

        GPUExtent2D result{};
        result.width  = std::max(1u, static_cast<uint>(width * fb_xscale));
        result.height = std::max(1u, static_cast<uint>(height * fb_yscale));
        return result;
    }

    void init(GPUDevice dev, const GPUSurfaceDescriptor& surface_desc)
    {
        device = dev;
        desc   = surface_desc;
        recreate();
    }

    void recreate()
    {
        if (!device.valid()) return;

        extent = query_extent();

        uint frame_count = std::max(1u, desc.frames);

        for (auto& frame : frames) {
            frame.destroy();
        }
        frames.clear();
        frames.resize(frame_count);

        GPUTextureDescriptor tex_desc{};
        tex_desc.size            = GPUExtent3D{extent.width, extent.height, 1};
        tex_desc.format          = format;
        tex_desc.dimension       = GPUTextureDimension::x2D;
        tex_desc.mip_level_count = 1;
        tex_desc.array_layers    = 1;
        tex_desc.sample_count    = 1;
        tex_desc.usage           = GPUTextureUsage::RENDER_ATTACHMENT | GPUTextureUsage::COPY_SRC | GPUTextureUsage::COPY_DST | GPUTextureUsage::TEXTURE_BINDING;
        tex_desc.label           = "headless_surface_texture";

        GPUTextureViewDescriptor view_desc{};
        view_desc.format            = format;
        view_desc.dimension         = GPUTextureViewDimension::x2D;
        view_desc.aspect            = GPUTextureAspect::COLOR;
        view_desc.base_mip_level    = 0;
        view_desc.mip_level_count   = 1;
        view_desc.base_array_layer  = 0;
        view_desc.array_layer_count = 1;
        view_desc.label             = "headless_surface_view";

        for (uint i = 0; i < frame_count; ++i) {
            frames[i].texture   = device.create_texture(tex_desc);
            frames[i].view      = frames[i].texture.create_view(view_desc);
            frames[i].in_flight = false;
        }

        current_frame_index = 0;
        acquired            = false;
    }

    void destroy()
    {
        for (auto& frame : frames) {
            frame.destroy();
        }
        frames.clear();
        acquired = false;
    }

    bool acquire_next_frame(
        GPUTextureHandle&     out_texture,
        GPUTextureViewHandle& out_view,
        GPUFenceHandle&       out_available,
        GPUFenceHandle&       out_complete,
        bool&                 out_suboptimal)
    {
        if (frames.empty()) return false;

        auto desired = query_extent();
        if (desired.width != extent.width || desired.height != extent.height) {
            device.wait();
            recreate();
        }

        auto& frame = frames.at(current_frame_index);
        if (frame.in_flight && frame.fence.valid()) {
            frame.fence.wait();
            frame.fence.destroy();
            frame.in_flight = false;
        }

        acquired       = true;
        out_texture    = frame.texture.handle.raw();
        out_view       = frame.view.handle.raw();
        out_available  = {};
        out_complete   = {};
        out_suboptimal = false;
        return true;
    }

    bool present_curr_frame()
    {
        if (!acquired || frames.empty()) return false;
        acquired = false;

        auto& frame = frames.at(current_frame_index);
        if (frame.fence.valid()) {
            frame.fence.destroy();
        }

        frame.fence = device.create_fence();
        if (frame.fence.valid()) {
            GPUCommandBufferDescriptor cmd_desc{};
            cmd_desc.queue = GPUQueueType::DEFAULT;
            cmd_desc.label = "headless_present_sync";

            auto cmd = device.create_command_buffer(cmd_desc);
            cmd.signal(frame.fence, GPUBarrierSync::ALL);
            cmd.submit();
            frame.in_flight = true;
        }

        current_frame_index = (current_frame_index + 1) % static_cast<uint>(frames.size());
        return true;
    }
};

struct HeadlessSurfaceDeleter
{
    void operator()(HeadlessSurface* surface) const
    {
        if (surface) {
            surface->destroy();
        }
    }
};

struct HeadlessSlotState
{
    RenderAPI                                        api      = {};
    Slotmap<HeadlessSurface, HeadlessSurfaceDeleter> surfaces = {};

    void clear_surfaces()
    {
        for (auto& surface : surfaces) {
            surface.destroy();
        }
        surfaces = {};
    }
};

static Array<HeadlessSlotState, MAX_RHI_SLOTS>& get_headless_slots()
{
    static Array<HeadlessSlotState, MAX_RHI_SLOTS> slots{};
    return slots;
}

template <uint Slot>
static bool create_surface_for(GPUSurfaceHandle& surface, const GPUSurfaceDescriptor& desc)
{
    auto& slot = get_headless_slots().at(Slot);

    GPUDevice dev{};
    dev.rhi = Slot;

    HeadlessSurface obj{};
    obj.init(dev, desc);

    auto ind = slot.surfaces.add(std::move(obj));
    surface  = GPUSurfaceHandle::create(ind);
    return true;
}

template <uint Slot>
static void delete_surface_for(GPUSurfaceHandle surface)
{
    auto& slot = get_headless_slots().at(Slot);
    slot.surfaces.remove(surface.to_slotmap_handle<HeadlessSurface>());
}

template <uint Slot>
static bool get_surface_extent_for(GPUSurfaceHandle surface, GPUExtent2D& extent)
{
    auto& slot = get_headless_slots().at(Slot);
    if (auto swp = slot.surfaces.find(surface.to_slotmap_handle<HeadlessSurface>())) {
        extent = swp->extent;
        return true;
    }
    return false;
}

template <uint Slot>
static bool get_surface_format_for(GPUSurfaceHandle surface, GPUTextureFormat& format)
{
    auto& slot = get_headless_slots().at(Slot);
    if (auto swp = slot.surfaces.find(surface.to_slotmap_handle<HeadlessSurface>())) {
        format = swp->format;
        return true;
    }
    return false;
}

template <uint Slot>
static uint get_surface_frames_for(GPUSurfaceHandle surface)
{
    auto& slot = get_headless_slots().at(Slot);
    if (auto swp = slot.surfaces.find(surface.to_slotmap_handle<HeadlessSurface>())) {
        return static_cast<uint>(swp->frames.size());
    }
    return 0;
}

template <uint Slot>
static bool acquire_next_frame_for(
    GPUSurfaceHandle      surface,
    GPUTextureHandle&     texture,
    GPUTextureViewHandle& view,
    GPUFenceHandle&       available,
    GPUFenceHandle&       complete,
    bool&                 suboptimal)
{
    auto& slot = get_headless_slots().at(Slot);
    if (auto swp = slot.surfaces.find(surface.to_slotmap_handle<HeadlessSurface>())) {
        return swp->acquire_next_frame(texture, view, available, complete, suboptimal);
    }
    return false;
}

template <uint Slot>
static bool present_curr_frame_for(GPUSurfaceHandle surface)
{
    auto& slot = get_headless_slots().at(Slot);
    if (auto swp = slot.surfaces.find(surface.to_slotmap_handle<HeadlessSurface>())) {
        return swp->present_curr_frame();
    }
    return false;
}

template <uint Slot>
static void bind_surface_api(RenderAPI& api)
{
    api.create_surface     = create_surface_for<Slot>;
    api.delete_surface     = delete_surface_for<Slot>;
    api.get_surface_extent = get_surface_extent_for<Slot>;
    api.get_surface_format = get_surface_format_for<Slot>;
    api.get_surface_frames = get_surface_frames_for<Slot>;
    api.acquire_next_frame = acquire_next_frame_for<Slot>;
    api.present_curr_frame = present_curr_frame_for<Slot>;
}

template <usize... Is>
static void bind_surface_api_dispatch(uint slot, RenderAPI& api, std::index_sequence<Is...>)
{
    ((slot == Is ? (bind_surface_api<static_cast<uint>(Is)>(api), void()) : void()), ...);
}

RenderAPI* RHIHeadlessOverlay::init(uint rhi_slot, RenderAPI* base_api)
{
    if (rhi_slot >= MAX_RHI_SLOTS || base_api == nullptr) {
        return base_api;
    }

    auto& state = get_headless_slots().at(rhi_slot);
    state.clear_surfaces();
    state.api = *base_api;
    bind_surface_api_dispatch(rhi_slot, state.api, std::make_index_sequence<MAX_RHI_SLOTS>{});
    return &state.api;
}

void RHIHeadlessOverlay::shutdown(uint rhi_slot)
{
    if (rhi_slot >= MAX_RHI_SLOTS) {
        return;
    }

    get_headless_slots().at(rhi_slot).clear_surfaces();
}
