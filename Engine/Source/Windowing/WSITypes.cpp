#include <Lyra/Windowing.hpp>
#include <Lyra/Utilities/Macros.h>
#include <Lyra/Utilities/Plugin.h>

using namespace lyra;

// forward declarations for inlined plugins
FORWARD_DECLARE_API(lyra::mockwindow, WindowAPI)

using WindowPlugin        = Plugin<WindowAPI>;
using BuiltinWindowPlugin = BuiltinPlugin<WindowAPI>;

static Own<WindowPlugin>        WINDOW_PLUGIN;
static Own<BuiltinWindowPlugin> BUILTIN_WINDOW_PLUGIN;
static WindowAPI*               WINDOW_API         = nullptr;
static uint                     ACTIVE_WINDOW_INIT = 0;
static bool                     IN_EVENT_LOOP      = false;

static void unload_window_plugin()
{
    WINDOW_API = nullptr;
    BUILTIN_WINDOW_PLUGIN.reset();
    WINDOW_PLUGIN.reset();
}

Result<OwnedResource<Window>> Window::init(const WindowDescriptor& descriptor)
{
    if (ACTIVE_WINDOW_INIT > 0) {
        return make_unexpected("Call Window::init() exactly once!");
    }

    if (WINDOW_API != nullptr) {
        unload_window_plugin();
    }

    String plugin_label;
    switch (descriptor.backend) {
        case WindowBackend::GLFW:
        {
            plugin_label  = "lyra-glfw";
            WINDOW_PLUGIN = std::make_unique<WindowPlugin>();
            auto loaded   = WINDOW_PLUGIN->load("lyra-glfw");
            if (!loaded) {
                unload_window_plugin();
                return make_unexpected("Failed to load WSI plugin 'lyra-glfw': " + loaded.error());
            }
            WINDOW_API = WINDOW_PLUGIN->get_api();
            break;
        }
        case WindowBackend::MOCK:
        {
            plugin_label          = "lyra-mockwindow";
            BUILTIN_WINDOW_PLUGIN = std::make_unique<BuiltinWindowPlugin>(
                lyra::mockwindow::create,
                lyra::mockwindow::prepare,
                lyra::mockwindow::cleanup);
            WINDOW_API = BUILTIN_WINDOW_PLUGIN->get_api();
            break;
        }
    }

    auto api = Window::api();
    if (!api || !api->create_window) {
        unload_window_plugin();
        return make_unexpected("WSI plugin '" + plugin_label + "' missing create_window entry point");
    }

    OwnedResource<Window> window(new Window());
    if (!api->create_window(descriptor, window->handle)) {
        unload_window_plugin();
        return make_unexpected("Failed to create WSI window");
    }

    ACTIVE_WINDOW_INIT++;
    return window;
}

WindowAPI* Window::api()
{
    return WINDOW_API;
}

void Window::loop()
{
    EventLoop::bind(*this);
    EventLoop::run();
}

void Window::close()
{
    if (this->handle.valid() && Window::api() && Window::api()->delete_window) {
        Window::api()->delete_window(this->handle);
    }
}

void Window::set_on_close_requested(WindowCloseRequestedCallback callback)
{
    if (this->handle.valid() && Window::api() && Window::api()->set_on_close_requested) {
        Window::api()->set_on_close_requested(this->handle, callback);
    }
}

void Window::clear_on_close_requested()
{
    set_on_close_requested({});
}

void Window::destroy()
{
    if (this->handle.valid() && Window::api() && Window::api()->delete_window) {
        Window::api()->delete_window(this->handle);
        this->handle = {};
    }

    if (ACTIVE_WINDOW_INIT > 0) {
        ACTIVE_WINDOW_INIT--;
    }

    if (ACTIVE_WINDOW_INIT == 0 && !IN_EVENT_LOOP) {
        unload_window_plugin();
    }
}

void Window::get_position(int& width, int& height) const
{
    if (Window::api() && Window::api()->get_window_pos) {
        Window::api()->get_window_pos(this->handle, width, height);
    }
}

void Window::get_extent(uint& width, uint& height) const
{
    if (Window::api() && Window::api()->get_window_size) {
        Window::api()->get_window_size(this->handle, width, height);
    }
}

void Window::get_content_scale(float& xscale, float& yscale) const
{
    if (Window::api() && Window::api()->get_content_scale) {
        Window::api()->get_content_scale(this->handle, xscale, yscale);
    } else {
        xscale = 1.0f;
        yscale = 1.0f;
    }
}

void Window::get_framebuffer_scale(float& xscale, float& yscale) const
{
    if (Window::api() && Window::api()->get_framebuffer_scale) {
        Window::api()->get_framebuffer_scale(this->handle, xscale, yscale);
    } else {
        xscale = 1.0f;
        yscale = 1.0f;
    }
}

void Window::set_cursor_mode(CursorMode mode)
{
    if (Window::api() && Window::api()->set_cursor_mode) {
        Window::api()->set_cursor_mode(this->handle, mode);
    }
}

CursorMode Window::get_cursor_mode() const
{
    if (Window::api() && Window::api()->get_cursor_mode) {
        return Window::api()->get_cursor_mode(this->handle);
    }
    return CursorMode::NORMAL;
}

void Window::set_cursor_pos(float xpos, float ypos)
{
    if (Window::api() && Window::api()->set_cursor_pos) {
        Window::api()->set_cursor_pos(this->handle, xpos, ypos);
    }
}

Vector2 Window::get_cursor_pos() const
{
    if (Window::api() && Window::api()->get_cursor_pos) {
        float x = 0.0f, y = 0.0f;
        Window::api()->get_cursor_pos(this->handle, x, y);
        return Vector2(x, y);
    }
    return Vector2(0.0f);
}

void Window::dispatch(WindowEvent event)
{
    switch (event) {
        case WindowEvent::START:
            for (auto& cb : callbacks.start)
                cb(*this);
            break;
        case WindowEvent::CLOSE:
            // invoke callbacks in reverse order
            for (auto it = callbacks.close.rbegin(); it != callbacks.close.rend(); it++)
                (*it)(*this);
            handle = {};
            break;
        case WindowEvent::TIMER:
            for (auto& cb : callbacks.timer)
                cb(*this);
            break;
        case WindowEvent::UPDATE:
            inputs.update(handle);
            for (auto& cb : callbacks.update)
                cb(*this);
            break;
        case WindowEvent::RENDER:
            for (auto& cb : callbacks.render)
                cb(*this);
            break;
        case WindowEvent::RESIZE:
            for (auto& cb : callbacks.resize)
                cb(*this);
            break;
    }
}

void EventLoop::bind(Window& window)
{
    if (Window::api() && Window::api()->bind_window_callback) {
        auto callback = WindowCallback::create<Window, &Window::dispatch>(window);
        Window::api()->bind_window_callback(window.handle, callback);
    }
}

void EventLoop::run()
{
    if (!Window::api() || !Window::api()->run_in_loop) {
        return;
    }

    struct LoopGuard
    {
        LoopGuard() { IN_EVENT_LOOP = true; }
        ~LoopGuard()
        {
            IN_EVENT_LOOP = false;
            if (ACTIVE_WINDOW_INIT == 0) {
                unload_window_plugin();
            }
        }
    } guard;

    Window::api()->run_in_loop();
}
