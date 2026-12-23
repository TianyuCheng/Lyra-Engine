#include <doctest/doctest.h>

#include <Lyra/Runtime.hpp>
#include <Lyra/Graphics.hpp>
#include <Lyra/Windowing.hpp>

using namespace lyra;

static void run_offscreen_swapchain_clear_test(RHIBackend backend, RHIFlags flags)
{
    mockwindow::reset();

    WindowDescriptor win_desc{};
    win_desc.title   = "Headless Offscreen Test";
    win_desc.width   = 64;
    win_desc.height  = 64;
    win_desc.backend = WindowBackend::MOCK;

    auto win_res = Window::init(win_desc);
    REQUIRE(win_res.has_value());
    auto win = std::move(*win_res);

    WindowHandle handle = *win;
    CHECK(handle.window != nullptr);
    CHECK(handle.native == nullptr);

    RHIDescriptor rhi_desc{};
    rhi_desc.backend = backend;
    rhi_desc.flags   = flags;
    rhi_desc.window  = handle;

    auto rhi = RHI::init(rhi_desc);
    REQUIRE(rhi != nullptr);

    auto adapter = rhi->request_adapter({});
    REQUIRE(adapter.valid());

    GPUDeviceDescriptor dev_desc{};
    dev_desc.label = "headless_test_device";
    auto device    = adapter.request_device(dev_desc);
    REQUIRE(device.valid());

    GPUSurfaceDescriptor srf_desc{};
    srf_desc.label        = "headless_surface";
    srf_desc.window       = handle;
    srf_desc.present_mode = GPUPresentMode::Fifo;
    srf_desc.frames       = 3;

    auto surface = rhi->request_surface(srf_desc);
    REQUIRE(surface.valid());

    auto extent = surface.get_current_extent();
    CHECK(extent.width == 64);
    CHECK(extent.height == 64);
    CHECK(surface.get_image_count() >= 2);
    CHECK(surface.get_current_format() == GPUTextureFormat::BGRA8UNORM);

    constexpr uint ROW_PITCH   = 256; // >= 64 * 4 and 256-byte aligned for D3D12/Vulkan/Metal
    constexpr uint BUFFER_SIZE = ROW_PITCH * 64;

    GPUBufferDescriptor readback_desc{};
    readback_desc.label = "headless_readback";
    readback_desc.size  = BUFFER_SIZE;
    readback_desc.usage = GPUBufferUsage::COPY_DST | GPUBufferUsage::MAP_READ;
    auto readback       = device.create_buffer(readback_desc);
    REQUIRE(readback.valid());

    // Run 4 frames (> frames_in_flight) to verify ring-buffer fence/semaphore wraparound
    for (uint frame_idx = 0; frame_idx < 4; ++frame_idx) {
        RHI::new_frame();

        auto backbuffer = surface.get_current_texture();
        REQUIRE(backbuffer.texture.valid());
        REQUIRE(backbuffer.view.valid());
        CHECK_FALSE(backbuffer.suboptimal);

        GPUCommandBufferDescriptor cmd_desc{};
        cmd_desc.queue = GPUQueueType::DEFAULT;
        cmd_desc.label = "headless_clear";
        auto cmd       = device.create_command_buffer(cmd_desc);
        cmd.wait(backbuffer.available, GPUBarrierSync::RENDER_TARGET);

        cmd.resource_barrier(state_transition(backbuffer.texture, undefined_texture_state(), color_attachment_texture_state()));

        GPURenderPassColorAttachment color_att{};
        color_att.view        = backbuffer.view;
        color_att.load_op     = GPULoadOp::CLEAR;
        color_att.store_op    = GPUStoreOp::STORE;
        color_att.clear_value = GPUColor{0.25f, 0.50f, 0.75f, 1.0f};

        GPURenderPassDescriptor pass_desc{};
        pass_desc.color_attachments = color_att;

        cmd.begin_render_pass(pass_desc);
        cmd.end_render_pass();

        // Exercise standard PRESENT barrier transition (must work cleanly in offscreen mode)
        cmd.resource_barrier(state_transition(backbuffer.texture, color_attachment_texture_state(), present_src_texture_state()));

        // Read back on the final frame to verify rendered pixels
        if (frame_idx == 3) {
            cmd.resource_barrier(state_transition(backbuffer.texture, present_src_texture_state(), copy_src_texture_state()));

            GPUTexelCopyTextureInfo src{};
            src.texture = backbuffer.texture;
            src.aspect  = GPUTextureAspect::COLOR;

            GPUTexelCopyBufferInfo dst{};
            dst.buffer         = readback;
            dst.bytes_per_row  = ROW_PITCH;
            dst.rows_per_image = 64;

            cmd.copy_texture_to_buffer(src, dst, GPUExtent3D{64, 64, 1});
            cmd.resource_barrier(state_transition(backbuffer.texture, copy_src_texture_state(), present_src_texture_state()));
        }

        cmd.signal(backbuffer.complete, GPUBarrierSync::ALL);
        cmd.submit();

        backbuffer.present();
        RHI::end_frame();
    }

    device.wait();

    readback.map(GPUMapMode::READ, 0, BUFFER_SIZE);
    auto mapped = readback.get_mapped_range();
    REQUIRE(mapped.data != nullptr);
    REQUIRE(mapped.size >= BUFFER_SIZE);

    const auto px = reinterpret_cast<const ubyte*>(mapped.data);
    // BGRA8UNORM: B ~= 0.75 * 255 (191), G ~= 0.50 * 255 (128), R ~= 0.25 * 255 (64), A == 255
    CHECK(std::abs(static_cast<int>(px[0]) - 191) <= 2);
    CHECK(std::abs(static_cast<int>(px[1]) - 128) <= 2);
    CHECK(std::abs(static_cast<int>(px[2]) - 64) <= 2);
    CHECK(px[3] == 255);
    readback.unmap();

    // Test dynamic resize + empty present path (no work submitted)
    mockwindow::simulate_resize(handle, 96, 48);
    RHI::new_frame();
    auto resized_bb = surface.get_current_texture();
    REQUIRE(resized_bb.texture.valid());
    auto resized_extent = surface.get_current_extent();
    CHECK(resized_extent.width == 96);
    CHECK(resized_extent.height == 48);
    resized_bb.present();
    RHI::end_frame();

    device.wait();
    readback.destroy();
    surface.destroy();
    rhi.reset();
    win.reset();
}

TEST_CASE("windowing::mock_lifecycle" * doctest::description("MockWindow creation, properties, monitors, and re-initialization"))
{
    mockwindow::reset();

    SUBCASE("Window properties, scales, cursor, clipboard, and monitors")
    {
        WindowDescriptor desc{};
        desc.title   = "Unit Test Window";
        desc.width   = 800;
        desc.height  = 600;
        desc.backend = WindowBackend::MOCK;

        auto win_res = Window::init(desc);
        REQUIRE(win_res.has_value());
        auto win = std::move(*win_res);

        REQUIRE(Window::api() != nullptr);
        CHECK(StringView(Window::api()->get_api_name()) == "MockWindow");

        WindowHandle handle = *win;
        CHECK(handle.valid());
        CHECK(handle.window != nullptr);
        CHECK(handle.native == nullptr);

        // Second init while first window is active must fail
        auto second = Window::init(desc);
        CHECK_FALSE(second.has_value());

        // Extent
        uint w = 0, h = 0;
        win->get_extent(w, h);
        CHECK(w == 800);
        CHECK(h == 600);

        Window::api()->set_window_size(handle, 1024, 768);
        win->get_extent(w, h);
        CHECK(w == 1024);
        CHECK(h == 768);

        // Position
        Window::api()->set_window_pos(handle, 120, 240);
        int px = 0, py = 0;
        win->get_position(px, py);
        CHECK(px == 120);
        CHECK(py == 240);

        // Title, clipboard, alpha, focus, minimized
        CHECK(StringView(Window::api()->get_window_title(handle)) == "Unit Test Window");
        Window::api()->set_window_title(handle, "Renamed Window");
        CHECK(StringView(Window::api()->get_window_title(handle)) == "Renamed Window");

        Window::api()->set_clipboard_text(handle, "clipboard payload");
        CHECK(StringView(Window::api()->get_clipboard_text(handle)) == "clipboard payload");

        Window::api()->set_window_alpha(handle, 0.5f);
        CHECK(Window::api()->get_window_alpha(handle) == doctest::Approx(0.5f));

        CHECK(Window::api()->get_window_focus(handle));
        mockwindow::push_focus(handle, false);
        CHECK_FALSE(Window::api()->get_window_focus(handle));
        Window::api()->set_window_focus(handle);
        CHECK(Window::api()->get_window_focus(handle));

        CHECK_FALSE(Window::api()->get_window_minimized(handle));
        mockwindow::set_minimized(handle, true);
        CHECK(Window::api()->get_window_minimized(handle));

        // Cursor mode & position
        win->set_cursor_mode(CursorMode::LOCKED);
        CHECK(win->get_cursor_mode() == CursorMode::LOCKED);
        win->set_cursor_pos(320.5f, 180.25f);
        auto cpos = win->get_cursor_pos();
        CHECK(cpos.x == doctest::Approx(320.5f));
        CHECK(cpos.y == doctest::Approx(180.25f));

        // Scales
        mockwindow::set_content_scale(handle, 2.0f, 2.0f);
        mockwindow::set_framebuffer_scale(handle, 2.0f, 2.0f);
        float csx = 0.0f, csy = 0.0f, fsx = 0.0f, fsy = 0.0f;
        win->get_content_scale(csx, csy);
        win->get_framebuffer_scale(fsx, fsy);
        CHECK(csx == doctest::Approx(2.0f));
        CHECK(csy == doctest::Approx(2.0f));
        CHECK(fsx == doctest::Approx(2.0f));
        CHECK(fsy == doctest::Approx(2.0f));

        // Monitors
        uint monitor_count = 0;
        Window::api()->list_monitors(monitor_count, nullptr);
        REQUIRE(monitor_count == 1);
        MonitorInfo mon{};
        Window::api()->list_monitors(monitor_count, &mon);
        CHECK(mon.monitor_width == 1920);
        CHECK(mon.monitor_height == 1080);

        win.reset();
        CHECK(Window::api() == nullptr);
    }

    SUBCASE("Re-initialization after destroy and FULLSCREEN flag")
    {
        WindowDescriptor desc{};
        desc.width   = 640;
        desc.height  = 360;
        desc.flags   = WindowFlag::FULLSCREEN;
        desc.backend = WindowBackend::MOCK;

        auto win_res = Window::init(desc);
        REQUIRE(win_res.has_value());
        auto win = std::move(*win_res);

        uint w = 0, h = 0;
        win->get_extent(w, h);
        CHECK(w == 1920);
        CHECK(h == 1080);

        win.reset();
        CHECK(Window::api() == nullptr);
    }
}

TEST_CASE("windowing::mock_event_loop_and_input" * doctest::description("MockWindow event loop stepping, max_frames, resize, and synthetic input injection"))
{
    mockwindow::reset();

    struct Recorder
    {
        Vector<WindowEvent> events;
        int                 update_count      = 0;
        int                 render_count      = 0;
        bool                saw_key_pressed   = false;
        bool                saw_key_down      = false;
        bool                saw_key_released  = false;
        bool                saw_mouse_pressed = false;
        bool                saw_file_drop     = false;
        bool                saw_focus_cleared = false;
        Vector2             last_mouse_pos    = {};
        Vector2             last_mouse_scroll = {};

        void on_start(const Window&) { events.push_back(WindowEvent::START); }
        void on_close(const Window&) { events.push_back(WindowEvent::CLOSE); }
        void on_resize(const Window&) { events.push_back(WindowEvent::RESIZE); }
        void on_render(const Window&)
        {
            events.push_back(WindowEvent::RENDER);
            render_count++;
        }
        void on_update(const Window& win)
        {
            events.push_back(WindowEvent::UPDATE);
            const auto& input = win.get_input_state();
            if (update_count == 0) {
                saw_key_pressed   = input.is_key_pressed(KeyButton::W);
                saw_key_down      = input.is_key_down(KeyButton::W);
                saw_mouse_pressed = input.is_mouse_pressed(MouseButton::LEFT);
                last_mouse_pos    = input.get_mouse_position();
                last_mouse_scroll = input.get_mouse_scroll();
                saw_file_drop     = input.has_dropped_files() && input.get_dropped_files().size() == 2;
            } else if (update_count == 1) {
                saw_key_released = input.is_key_released(KeyButton::W);
            } else if (update_count == 2) {
                saw_focus_cleared = !input.is_key_down(KeyButton::SPACE);
            }
            update_count++;
        }
    };

    SUBCASE("Manual frame stepping and synthetic input injection")
    {
        WindowDescriptor desc{};
        desc.width   = 640;
        desc.height  = 480;
        desc.backend = WindowBackend::MOCK;

        auto win_res = Window::init(desc);
        REQUIRE(win_res.has_value());
        auto win = std::move(*win_res);

        Recorder rec;
        win->bind<WindowEvent::START, &Recorder::on_start>(rec);
        win->bind<WindowEvent::UPDATE, &Recorder::on_update>(rec);
        win->bind<WindowEvent::RENDER, &Recorder::on_render>(rec);
        win->bind<WindowEvent::RESIZE, &Recorder::on_resize>(rec);
        win->bind<WindowEvent::CLOSE, &Recorder::on_close>(rec);
        EventLoop::bind(*win);

        WindowHandle handle = *win;

        // Frame 0: press W, left mouse, move, wheel, drop files
        mockwindow::push_key(handle, KeyButton::W, ButtonState::ON);
        mockwindow::push_key(handle, KeyButton::SPACE, ButtonState::ON);
        mockwindow::push_mouse_button(handle, MouseButton::LEFT, ButtonState::ON);
        mockwindow::push_mouse_move(handle, 100.0f, 200.0f);
        mockwindow::push_mouse_wheel(handle, 1.0f, -2.0f);
        CString dropped[] = {"a.gltf", "b.png"};
        mockwindow::push_file_drop(handle, View<CString>(dropped, 2));

        CHECK(mockwindow::step_frame());
        CHECK(rec.saw_key_pressed);
        CHECK(rec.saw_key_down);
        CHECK(rec.saw_mouse_pressed);
        CHECK(rec.last_mouse_pos.x == doctest::Approx(100.0f));
        CHECK(rec.last_mouse_pos.y == doctest::Approx(200.0f));
        CHECK(rec.last_mouse_scroll.x == doctest::Approx(1.0f));
        CHECK(rec.last_mouse_scroll.y == doctest::Approx(-2.0f));
        CHECK(rec.saw_file_drop);

        // Resize between frames
        mockwindow::simulate_resize(handle, 1280, 720);
        uint w = 0, h = 0;
        win->get_extent(w, h);
        CHECK(w == 1280);
        CHECK(h == 720);

        // Frame 1: release W
        mockwindow::push_key(handle, KeyButton::W, ButtonState::OFF);
        CHECK(mockwindow::step_frame());
        CHECK(rec.saw_key_released);

        // Frame 2: lose focus (should clear held SPACE)
        mockwindow::push_focus(handle, false);
        CHECK(mockwindow::step_frame());
        CHECK(rec.saw_focus_cleared);

        // Request close before next step -> closes window and ends loop
        mockwindow::request_close(handle);
        CHECK_FALSE(mockwindow::step_frame());

        CHECK(rec.update_count == 3);
        CHECK(rec.render_count == 3);
        CHECK(mockwindow::get_frame_count() == 3);
        REQUIRE(rec.events.size() >= 8);
        CHECK(rec.events.front() == WindowEvent::START);
        CHECK(rec.events.back() == WindowEvent::CLOSE);
    }

    SUBCASE("Bounded loop via set_max_frames")
    {
        WindowDescriptor desc{};
        desc.width   = 320;
        desc.height  = 240;
        desc.backend = WindowBackend::MOCK;

        auto win_res = Window::init(desc);
        REQUIRE(win_res.has_value());
        auto win = std::move(*win_res);

        Recorder rec;
        win->bind<WindowEvent::START, &Recorder::on_start>(rec);
        win->bind<WindowEvent::UPDATE, &Recorder::on_update>(rec);
        win->bind<WindowEvent::RENDER, &Recorder::on_render>(rec);
        win->bind<WindowEvent::CLOSE, &Recorder::on_close>(rec);

        mockwindow::set_max_frames(3);
        win->loop();

        CHECK(rec.update_count == 3);
        CHECK(rec.render_count == 3);
        CHECK(rec.events.front() == WindowEvent::START);
        CHECK(rec.events.back() == WindowEvent::CLOSE);
    }
}

TEST_CASE("windowing::mock_surface_and_headless_rendering" * doctest::description("MockWindow integrated with MockGPU, SoftGPU, and native GPU offscreen swapchains"))
{
    SUBCASE("HeadlessSurface reflects MockWindow extent, framebuffer scale, and frame count")
    {
        mockwindow::reset();

        WindowDescriptor win_desc{};
        win_desc.width   = 640;
        win_desc.height  = 360;
        win_desc.backend = WindowBackend::MOCK;

        auto win_res = Window::init(win_desc);
        REQUIRE(win_res.has_value());
        auto win = std::move(*win_res);

        WindowHandle handle = *win;
        mockwindow::set_framebuffer_scale(handle, 2.0f, 2.0f);

        RHIDescriptor rhi_desc{};
        rhi_desc.backend = RHIBackend::SOFTGPU;
        rhi_desc.window  = handle;
        auto rhi         = RHI::init(rhi_desc);
        REQUIRE(rhi != nullptr);
        auto adapter = rhi->request_adapter({});
        auto device  = adapter.request_device({});
        REQUIRE(device.valid());

        GPUSurfaceDescriptor srf_desc{};
        srf_desc.label  = "headless_scale_surface";
        srf_desc.window = handle;
        srf_desc.frames = 2;

        auto surface = rhi->request_surface(srf_desc);
        REQUIRE(surface.valid());

        auto ext = surface.get_current_extent();
        CHECK(ext.width == 1280);
        CHECK(ext.height == 720);
        CHECK(surface.get_image_count() == 2);
        CHECK(surface.get_current_format() == GPUTextureFormat::BGRA8UNORM);

        surface.destroy();
        rhi.reset();
        win.reset();
    }

    SUBCASE("SoftGPU headless Application run with MockWindow")
    {
        mockwindow::reset();
        mockwindow::set_max_frames(2);

        int init_count    = 0;
        int update_count  = 0;
        int render_count  = 0;
        int destroy_count = 0;

        struct HeadlessAppCallbacks
        {
            int* init_count;
            int* update_count;
            int* render_count;
            int* destroy_count;

            void on_init(AppContext& ctx)
            {
                (*init_count)++;
                auto surface = ctx.services.get<GPUSurface*>();
                REQUIRE(surface != nullptr);
                CHECK(surface->valid());
                auto ext = surface->get_current_extent();
                CHECK(ext.width == 160);
                CHECK(ext.height == 90);
            }
            void on_update(AppContext&) { (*update_count)++; }
            void on_render(AppContext& ctx)
            {
                (*render_count)++;
                auto surface = ctx.services.get<GPUSurface*>();
                auto bb      = surface->get_current_texture();
                CHECK(bb.texture.valid());
                CHECK(bb.view.valid());
                bb.present();
            }
            void on_destroy(AppContext&) { (*destroy_count)++; }
        } cb{&init_count, &update_count, &render_count, &destroy_count};

        {
            AppDescriptor app_desc{};
            app_desc.with_title("Headless SoftGPU App")
                .with_window_extent(160, 90)
                .with_window_backend(WindowBackend::MOCK)
                .with_graphics_backend(RHIBackend::SOFTGPU)
                .with_frames_in_flight(2);

            Application app(app_desc);
            app.bind<AppEvent::INIT, &HeadlessAppCallbacks::on_init>(cb);
            app.bind<AppEvent::UPDATE, &HeadlessAppCallbacks::on_update>(cb);
            app.bind<AppEvent::RENDER, &HeadlessAppCallbacks::on_render>(cb);
            app.bind<AppEvent::DESTROY, &HeadlessAppCallbacks::on_destroy>(cb);
            app.run();
        }

        CHECK(init_count == 1);
        CHECK(update_count == 2);
        CHECK(render_count == 2);
        CHECK(destroy_count == 1);
    }

#ifdef __APPLE__
    SUBCASE("Metal offscreen swapchain clear, readback, and resize with MockWindow")
    {
        run_offscreen_swapchain_clear_test(RHIBackend::METAL, RHIFlag::DEBUG);
    }

    SUBCASE("Vulkan offscreen swapchain clear, readback, and resize with MockWindow")
    {
        run_offscreen_swapchain_clear_test(RHIBackend::VULKAN, RHIFlag::DEBUG | RHIFlag::VALIDATION);
    }
#endif
}
