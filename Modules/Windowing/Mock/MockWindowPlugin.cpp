#include <algorithm>

#include <Lyra/Graphics.hpp>
#include <Lyra/Utilities/Logger.h>

#include "MockWindowPlugin.h"

using namespace lyra;

static Logger get_logger()
{
    static Logger LOGGER = create_logger("MockWindow", LogLevel::info);
    return LOGGER;
}

struct MockWindowState
{
    String     title               = "Lyra Engine";
    int        pos_x               = 0;
    int        pos_y               = 0;
    uint       width               = 1920;
    uint       height              = 1080;
    float      alpha               = 1.0f;
    bool       focused             = true;
    bool       minimized           = false;
    bool       visible             = true;
    bool       started             = false;
    float      content_scale_x     = 1.0f;
    float      content_scale_y     = 1.0f;
    float      framebuffer_scale_x = 1.0f;
    float      framebuffer_scale_y = 1.0f;
    CursorMode cursor_mode         = CursorMode::NORMAL;
    float      cursor_x            = 0.0f;
    float      cursor_y            = 0.0f;
    String     clipboard           = {};

    WindowCallback               callback           = {};
    WindowCloseRequestedCallback on_close_requested = {};
    WindowInputQuery             events             = {};

    Vector<String>  dropped_file_strings = {};
    Vector<CString> dropped_file_ptrs    = {};

    void push_event(const WindowInputEvent& event)
    {
        if (events.num_events < WindowInputQuery::MAX_EVENTS) {
            events.input_events.at(events.num_events++) = event;
        }
    }

    void reset_events()
    {
        events.num_events = 0;
        dropped_file_ptrs.clear();
        dropped_file_strings.clear();
    }
};

struct MockEventLoop
{
    Vector<WindowHandle>                 windows;
    Deque<WindowHandle>                  deferred_window_creation;
    Deque<WindowHandle>                  deferred_window_deletion;
    HashMap<void*, Own<MockWindowState>> states;
    Vector<MonitorInfo>                  monitors;
    uint                                 max_frames  = 0;
    uint                                 frame_count = 0;

    MockEventLoop()
    {
        reset_defaults();
    }

    void reset_defaults()
    {
        max_frames  = 0;
        frame_count = 0;
        monitors.clear();
        monitors.push_back(MonitorInfo{
            .monitor_pos_x   = 0,
            .monitor_pos_y   = 0,
            .monitor_width   = 1920,
            .monitor_height  = 1080,
            .workarea_pos_x  = 0,
            .workarea_pos_y  = 0,
            .workarea_width  = 1920,
            .workarea_height = 1080,
            .dpi_scale_x     = 1.0f,
            .dpi_scale_y     = 1.0f,
        });
    }

    MockWindowState* find(WindowHandle handle) const
    {
        if (!handle.window) return nullptr;
        auto it = states.find(handle.window);
        return it != states.end() ? it->second.get() : nullptr;
    }

    void defer_create(WindowHandle window)
    {
        deferred_window_creation.push_back(window);
    }

    void defer_delete(WindowHandle window)
    {
        deferred_window_deletion.push_back(window);
    }

    void update_windows()
    {
        while (!deferred_window_creation.empty()) {
            auto window = deferred_window_creation.front();
            deferred_window_creation.pop_front();
            if (states.find(window.window) != states.end()) {
                windows.push_back(window);
            }
        }

        while (!deferred_window_deletion.empty()) {
            auto window = deferred_window_deletion.front();
            deferred_window_deletion.pop_front();
            cleanup_window(window);
        }
    }

    void cleanup_window(WindowHandle window)
    {
        auto it = std::find_if(
            windows.begin(),
            windows.end(),
            [&](const WindowHandle& w) {
                return w.window == window.window;
            });

        if (it != windows.end()) {
            windows.erase(it);
        }

        auto state_it = states.find(window.window);
        if (state_it != states.end()) {
            auto state = std::move(state_it->second);
            states.erase(state_it);

            if (state && state->callback.is_valid()) {
                std::invoke(state->callback, WindowEvent::CLOSE);
            }
        }
    }

    void clear_windows()
    {
        windows.clear();
        deferred_window_creation.clear();
        deferred_window_deletion.clear();
        states.clear();
        frame_count = 0;
    }

    void clear_all()
    {
        clear_windows();
        reset_defaults();
    }
};

static MockEventLoop& get_loop()
{
    static MockEventLoop loop;
    return loop;
}

static CString get_api_name()
{
    return "MockWindow";
}

static void list_monitors(uint& count, MonitorInfo* monitor_infos)
{
    auto& loop = get_loop();
    count      = static_cast<uint>(loop.monitors.size());
    if (monitor_infos == nullptr) return;

    for (uint i = 0; i < count; i++) {
        monitor_infos[i] = loop.monitors.at(i);
    }
}

static bool create_window(const WindowDescriptor& desc, WindowHandle& window)
{
    auto& loop  = get_loop();
    auto  state = make_own<MockWindowState>();

    state->title  = desc.title ? desc.title : "Lyra Engine";
    state->width  = desc.width;
    state->height = desc.height;

    if (desc.flags.contains(WindowFlag::FULLSCREEN) && !loop.monitors.empty()) {
        state->width  = loop.monitors.at(0).monitor_width;
        state->height = loop.monitors.at(0).monitor_height;
    }

    void* key        = static_cast<void*>(state.get());
    window.window    = key;
    window.native    = nullptr;
    loop.states[key] = std::move(state);
    loop.defer_create(window);

    get_logger()->trace("create_window(title={}, {}x{})", desc.title ? desc.title : "", loop.states[key]->width, loop.states[key]->height);
    return true;
}

static void delete_window(WindowHandle window)
{
    if (!window.window) return;
    get_loop().defer_delete(window);
}

static void set_window_pos(WindowHandle window, int x, int y)
{
    if (auto state = get_loop().find(window)) {
        state->pos_x = x;
        state->pos_y = y;
    }
}

static void get_window_pos(WindowHandle window, int& x, int& y)
{
    if (auto state = get_loop().find(window)) {
        x = state->pos_x;
        y = state->pos_y;
    } else {
        x = 0;
        y = 0;
    }
}

static void set_window_size(WindowHandle window, uint width, uint height)
{
    if (auto state = get_loop().find(window)) {
        state->width  = width;
        state->height = height;
    }
}

static void get_window_size(WindowHandle window, uint& width, uint& height)
{
    if (auto state = get_loop().find(window)) {
        width  = state->width;
        height = state->height;
    } else {
        width  = 0;
        height = 0;
    }
}

static void set_window_focus(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        state->focused = true;
    }
}

static bool get_window_focus(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->focused;
    }
    return false;
}

static void set_window_alpha(WindowHandle window, float alpha)
{
    if (auto state = get_loop().find(window)) {
        state->alpha = alpha;
    }
}

static float get_window_alpha(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->alpha;
    }
    return 1.0f;
}

static void set_window_title(WindowHandle window, CString title)
{
    if (auto state = get_loop().find(window)) {
        state->title = title ? title : "";
    }
}

static CString get_window_title(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->title.c_str();
    }
    return "";
}

static void set_clipboard_text(WindowHandle window, CString text)
{
    if (auto state = get_loop().find(window)) {
        state->clipboard = text ? text : "";
    }
}

static CString get_clipboard_text(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->clipboard.c_str();
    }
    return "";
}

static void set_cursor_mode(WindowHandle window, CursorMode mode)
{
    if (auto state = get_loop().find(window)) {
        state->cursor_mode = mode;
    }
}

static CursorMode get_cursor_mode(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->cursor_mode;
    }
    return CursorMode::NORMAL;
}

static void set_cursor_pos(WindowHandle window, float xpos, float ypos)
{
    if (auto state = get_loop().find(window)) {
        state->cursor_x = xpos;
        state->cursor_y = ypos;
    }
}

static void get_cursor_pos(WindowHandle window, float& xpos, float& ypos)
{
    if (auto state = get_loop().find(window)) {
        xpos = state->cursor_x;
        ypos = state->cursor_y;
    } else {
        xpos = 0.0f;
        ypos = 0.0f;
    }
}

static void get_content_scale(WindowHandle window, float& xscale, float& yscale)
{
    if (auto state = get_loop().find(window)) {
        xscale = state->content_scale_x;
        yscale = state->content_scale_y;
    } else {
        xscale = 1.0f;
        yscale = 1.0f;
    }
}

static void get_framebuffer_scale(WindowHandle window, float& xscale, float& yscale)
{
    if (auto state = get_loop().find(window)) {
        xscale = state->framebuffer_scale_x;
        yscale = state->framebuffer_scale_y;
    } else {
        xscale = 1.0f;
        yscale = 1.0f;
    }
}

static bool get_window_minimized(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        return state->minimized;
    }
    return false;
}

static void bind_window_callback(WindowHandle window, WindowCallback callback)
{
    if (auto state = get_loop().find(window)) {
        state->callback = callback;
    }
}

static void set_on_close_requested(WindowHandle window, WindowCloseRequestedCallback callback)
{
    if (auto state = get_loop().find(window)) {
        state->on_close_requested = callback;
    }
}

static void query_input_events(WindowHandle window, WindowInputQuery& query)
{
    if (auto state = get_loop().find(window)) {
        query = state->events;
    } else {
        query.num_events = 0;
    }
}

static void show_window(WindowHandle window)
{
    if (auto state = get_loop().find(window)) {
        state->visible = true;
    }
}

static void run_in_loop()
{
    auto& loop                = get_loop();
    uint  frames_in_this_loop = 0;

    loop.update_windows();

    while (!loop.windows.empty()) {
        if (loop.max_frames > 0 && frames_in_this_loop >= loop.max_frames) {
            auto open_windows = loop.windows;
            for (auto& w : open_windows) {
                loop.defer_delete(w);
            }
            loop.update_windows();
            break;
        }

        if (!lyra::mockwindow::step_frame()) {
            break;
        }

        frames_in_this_loop++;
    }

    if (RHI::api() != nullptr) {
        RHI::wait();
    }
}

namespace lyra::mockwindow
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_MOCKWINDOW_VERBOSITY"));
        get_loop().clear_windows();
    }

    void cleanup()
    {
        auto& loop         = get_loop();
        auto  open_windows = loop.windows;
        for (auto& w : open_windows) {
            loop.defer_delete(w);
        }
        loop.update_windows();
        loop.clear_all();
    }

    WindowAPI create()
    {
        auto api                   = WindowAPI{};
        api.get_api_name           = get_api_name;
        api.list_monitors          = list_monitors;
        api.create_window          = create_window;
        api.delete_window          = delete_window;
        api.set_window_pos         = set_window_pos;
        api.get_window_pos         = get_window_pos;
        api.set_window_size        = set_window_size;
        api.get_window_size        = get_window_size;
        api.set_window_focus       = set_window_focus;
        api.get_window_focus       = get_window_focus;
        api.set_window_alpha       = set_window_alpha;
        api.get_window_alpha       = get_window_alpha;
        api.set_window_title       = set_window_title;
        api.get_window_title       = get_window_title;
        api.set_clipboard_text     = set_clipboard_text;
        api.get_clipboard_text     = get_clipboard_text;
        api.set_cursor_mode        = set_cursor_mode;
        api.get_cursor_mode        = get_cursor_mode;
        api.set_cursor_pos         = set_cursor_pos;
        api.get_cursor_pos         = get_cursor_pos;
        api.get_content_scale      = get_content_scale;
        api.get_framebuffer_scale  = get_framebuffer_scale;
        api.get_window_minimized   = get_window_minimized;
        api.bind_window_callback   = bind_window_callback;
        api.set_on_close_requested = set_on_close_requested;
        api.query_input_events     = query_input_events;
        api.show_window            = show_window;
        api.run_in_loop            = run_in_loop;
        return api;
    }

    void push_event(WindowHandle window, const WindowInputEvent& event)
    {
        if (auto state = get_loop().find(window)) {
            state->push_event(event);
        }
    }

    void push_key(WindowHandle window, KeyButton key, ButtonState state)
    {
        WindowInputEvent event{};
        event.type              = WindowInputEvent::Type::KEY_BUTTON;
        event.key_button.button = key;
        event.key_button.state  = state;
        push_event(window, event);
    }

    void push_char(WindowHandle window, uint codepoint)
    {
        WindowInputEvent event{};
        event.type            = WindowInputEvent::Type::KEY_TYPING;
        event.key_typing.code = codepoint;
        push_event(window, event);
    }

    void push_mouse_button(WindowHandle window, MouseButton button, ButtonState state)
    {
        WindowInputEvent event{};
        event.type                = WindowInputEvent::Type::MOUSE_BUTTON;
        event.mouse_button.button = button;
        event.mouse_button.state  = state;
        push_event(window, event);
    }

    void push_mouse_move(WindowHandle window, float xpos, float ypos)
    {
        if (auto state = get_loop().find(window)) {
            state->cursor_x = xpos;
            state->cursor_y = ypos;

            WindowInputEvent event{};
            event.type            = WindowInputEvent::Type::MOUSE_MOVE;
            event.mouse_move.xpos = xpos;
            event.mouse_move.ypos = ypos;
            state->push_event(event);
        }
    }

    void push_mouse_wheel(WindowHandle window, float x, float y)
    {
        WindowInputEvent event{};
        event.type          = WindowInputEvent::Type::MOUSE_WHEEL;
        event.mouse_wheel.x = x;
        event.mouse_wheel.y = y;
        push_event(window, event);
    }

    void push_focus(WindowHandle window, bool focused)
    {
        if (auto state = get_loop().find(window)) {
            state->focused = focused;

            WindowInputEvent event{};
            event.type                 = WindowInputEvent::Type::WINDOW_FOCUS;
            event.window_focus.focused = focused;
            state->push_event(event);
        }
    }

    void push_file_drop(WindowHandle window, View<CString> files)
    {
        if (auto state = get_loop().find(window)) {
            state->dropped_file_strings.clear();
            state->dropped_file_ptrs.clear();
            state->dropped_file_strings.reserve(files.size());
            state->dropped_file_ptrs.reserve(files.size());

            for (auto file : files) {
                state->dropped_file_strings.emplace_back(file ? file : "");
            }
            for (const auto& s : state->dropped_file_strings) {
                state->dropped_file_ptrs.push_back(s.c_str());
            }

            WindowInputEvent event{};
            event.type            = WindowInputEvent::Type::FILE_DROP;
            event.file_drop.count = static_cast<uint>(state->dropped_file_ptrs.size());
            event.file_drop.files = state->dropped_file_ptrs.data();
            state->push_event(event);
        }
    }

    void simulate_resize(WindowHandle window, uint width, uint height)
    {
        if (auto state = get_loop().find(window)) {
            state->width  = width;
            state->height = height;

            WindowInputEvent event{};
            event.type                 = WindowInputEvent::Type::WINDOW_RESIZE;
            event.window_resize.width  = width;
            event.window_resize.height = height;
            state->push_event(event);

            if (state->callback.is_valid()) {
                std::invoke(state->callback, WindowEvent::RESIZE);
            }
        }
    }

    void request_close(WindowHandle window)
    {
        if (auto state = get_loop().find(window)) {
            if (state->on_close_requested.is_valid() && !std::invoke(state->on_close_requested)) {
                return;
            }
            WindowInputEvent event{};
            event.type = WindowInputEvent::Type::WINDOW_CLOSE;
            state->push_event(event);
        }
        delete_window(window);
    }

    void set_content_scale(WindowHandle window, float xscale, float yscale)
    {
        if (auto state = get_loop().find(window)) {
            state->content_scale_x = xscale;
            state->content_scale_y = yscale;
        }
    }

    void set_framebuffer_scale(WindowHandle window, float xscale, float yscale)
    {
        if (auto state = get_loop().find(window)) {
            state->framebuffer_scale_x = xscale;
            state->framebuffer_scale_y = yscale;
        }
    }

    void set_minimized(WindowHandle window, bool minimized)
    {
        if (auto state = get_loop().find(window)) {
            state->minimized = minimized;
        }
    }

    void set_monitors(View<MonitorInfo> monitors)
    {
        auto& loop = get_loop();
        loop.monitors.assign(monitors.begin(), monitors.end());
    }

    void set_max_frames(uint max_frames)
    {
        get_loop().max_frames = max_frames;
    }

    bool step_frame()
    {
        auto& loop = get_loop();

        loop.update_windows();
        if (loop.windows.empty()) {
            return false;
        }

        // START (once per newly opened window)
        {
            auto snapshot = loop.windows;
            for (auto& window : snapshot) {
                if (auto state = loop.find(window)) {
                    if (!state->started) {
                        state->started = true;
                        if (state->callback.is_valid()) {
                            std::invoke(state->callback, WindowEvent::START);
                        }
                    }
                }
            }
        }

        loop.update_windows();
        if (loop.windows.empty()) {
            return false;
        }

        // UPDATE
        {
            auto snapshot = loop.windows;
            for (auto& window : snapshot) {
                if (auto state = loop.find(window)) {
                    if (state->callback.is_valid()) {
                        std::invoke(state->callback, WindowEvent::UPDATE);
                    }
                }
            }
        }

        // RENDER
        bool has_rhi = (RHI::api() != nullptr);
        if (has_rhi) {
            RHI::new_frame();
        }
        {
            auto snapshot = loop.windows;
            for (auto& window : snapshot) {
                if (auto state = loop.find(window)) {
                    if (state->callback.is_valid()) {
                        std::invoke(state->callback, WindowEvent::RENDER);
                    }
                }
            }
        }
        if (has_rhi) {
            RHI::end_frame();
        }

        // RESET EVENTS
        for (auto& window : loop.windows) {
            if (auto state = loop.find(window)) {
                state->reset_events();
            }
        }

        loop.frame_count++;
        loop.update_windows();
        return !loop.windows.empty();
    }

    uint get_frame_count()
    {
        return get_loop().frame_count;
    }

    void reset()
    {
        get_loop().reset_defaults();
    }

} // namespace lyra::mockwindow
