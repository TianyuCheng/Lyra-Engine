#pragma once

#ifndef LYRA_ENGINE_WINDOWING_WSIMOCK_H
#define LYRA_ENGINE_WINDOWING_WSIMOCK_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

#include <Lyra/Windowing/WSIEnums.h>
#include <Lyra/Windowing/WSIEvent.h>
#include <Lyra/Windowing/WSIUtils.h>

namespace lyra::mockwindow
{
    /**
     * @brief Inject a raw input event into a mock window for the next frame.
     */
    void push_event(WindowHandle window, const WindowInputEvent& event);

    /**
     * @brief Inject a keyboard button press or release event.
     */
    void push_key(WindowHandle window, KeyButton key, ButtonState state);

    /**
     * @brief Inject a typed Unicode character event.
     */
    void push_char(WindowHandle window, uint codepoint);

    /**
     * @brief Inject a mouse button press or release event.
     */
    void push_mouse_button(WindowHandle window, MouseButton button, ButtonState state);

    /**
     * @brief Inject a cursor move event and update the mock cursor position.
     */
    void push_mouse_move(WindowHandle window, float xpos, float ypos);

    /**
     * @brief Inject a mouse wheel scroll event.
     */
    void push_mouse_wheel(WindowHandle window, float x, float y);

    /**
     * @brief Inject a window focus change event and update focus state.
     */
    void push_focus(WindowHandle window, bool focused);

    /**
     * @brief Inject a file drop event. Strings are copied and remain valid until the next frame reset.
     */
    void push_file_drop(WindowHandle window, View<CString> files);

    /**
     * @brief Update the mock window size, queue a resize event, and invoke WindowEvent::RESIZE.
     */
    void simulate_resize(WindowHandle window, uint width, uint height);

    /**
     * @brief Request closing a mock window (defers deletion and fires WindowEvent::CLOSE).
     */
    void request_close(WindowHandle window);

    /**
     * @brief Override the content DPI scale reported by a mock window.
     */
    void set_content_scale(WindowHandle window, float xscale, float yscale);

    /**
     * @brief Override the framebuffer scale reported by a mock window.
     */
    void set_framebuffer_scale(WindowHandle window, float xscale, float yscale);

    /**
     * @brief Set whether the mock window reports itself as minimized/iconified.
     */
    void set_minimized(WindowHandle window, bool minimized);

    /**
     * @brief Replace the virtual monitor list returned by list_monitors().
     */
    void set_monitors(View<MonitorInfo> monitors);

    /**
     * @brief Cap the number of frames executed by run_in_loop() (0 = run until all windows close).
     */
    void set_max_frames(uint max_frames);

    /**
     * @brief Manually step a single frame (START on first step, then UPDATE -> RENDER -> RESET_EVENTS).
     * @return true if at least one window remains open after stepping, false otherwise.
     */
    bool step_frame();

    /**
     * @brief Get the total number of frames completed since the last prepare() or reset().
     */
    uint get_frame_count();

    /**
     * @brief Reset frame counters, max_frames cap, and virtual monitors to defaults.
     */
    void reset();

} // namespace lyra::mockwindow

#endif // LYRA_ENGINE_WINDOWING_WSIMOCK_H
