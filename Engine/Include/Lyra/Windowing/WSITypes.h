#pragma once

#ifndef LYRA_ENGINE_WINDOWING_WSITYPES_H
#define LYRA_ENGINE_WINDOWING_WSITYPES_H

#include <Lyra/Utilities/Enums.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Pointer.h>
#include <Lyra/Utilities/Function.h>

#include <Lyra/Windowing/WSIDescs.h>
#include <Lyra/Windowing/WSIEnums.h>
#include <Lyra/Windowing/WSIEvent.h>
#include <Lyra/Windowing/WSIState.h>
#include <Lyra/Windowing/WSIUtils.h>

namespace lyra
{
    struct Window;
    struct WindowAPI;

    // clang-format off
    template <typename>   struct is_window_callback                                   : std::false_type {};
    template <>           struct is_window_callback<void(*)(const Window&)>           : std::true_type  {};
    template <typename C> struct is_window_callback<void (C::*)(const Window&)>       : std::true_type  {};
    template <typename C> struct is_window_callback<void (C::*)(const Window&) const> : std::true_type  {};
    // clang-format on

    struct Window
    {
        friend struct EventLoop;

        static auto init(const WindowDescriptor& descriptor) -> Result<OwnedResource<Window>>;

        static auto api() -> WindowAPI*;

        // implicit conversion
        operator WindowHandle() const { return handle; }

        // NOTE: only a convenience method for launching window and run.
        // use EventLoop::bind(...) and EventLoop::run() for multiple windows
        void loop();

        void close();

        void destroy();

        auto get_input_state() const -> const WindowInput& { return inputs; }
        auto get_input_state() -> WindowInput& { return inputs; }
        void reset_input_state() { inputs.reset(); }

        void set_cursor_mode(CursorMode mode);
        auto get_cursor_mode() const -> CursorMode;
        void set_cursor_pos(float xpos, float ypos);
        auto get_cursor_pos() const -> Vector2;

        void get_position(int& x, int& y) const;

        void get_extent(uint& width, uint& height) const;

        void get_content_scale(float& xscale, float& yscale) const;

        void get_framebuffer_scale(float& xscale, float& yscale) const;

        /// @brief Register a callback invoked when the user requests closing the window.
        ///        Return true to allow closing, or false to cancel the close request.
        void set_on_close_requested(WindowCloseRequestedCallback callback);

        /// @brief Clear any previously registered close request callback.
        void clear_on_close_requested();

        template <WindowEvent E, auto F>
        std::enable_if_t<is_window_callback<decltype(F)>::value, void> bind()
        {
            auto cb = WindowDelegate::create<F>();
            return bind<E>(cb);
        }

        template <WindowEvent E, auto F, typename Class>
        std::enable_if_t<is_window_callback<decltype(F)>::value, void> bind(Class& instance)
        {
            auto cb = WindowDelegate::create<Class, F>(instance);
            return bind<E>(cb);
        }

        template <WindowEvent E>
        void bind(WindowDelegate f)
        {
            if constexpr (E == WindowEvent::START) {
                callbacks.start.push_back(f);
            }

            if constexpr (E == WindowEvent::CLOSE) {
                callbacks.close.push_back(f);
            }

            if constexpr (E == WindowEvent::TIMER) {
                callbacks.timer.push_back(f);
            }

            if constexpr (E == WindowEvent::UPDATE) {
                callbacks.update.push_back(f);
            }

            if constexpr (E == WindowEvent::RENDER) {
                callbacks.render.push_back(f);
            }

            if constexpr (E == WindowEvent::RESIZE) {
                callbacks.resize.push_back(f);
            }
        }

    private:
        void dispatch(WindowEvent event);

        WindowCallbacks callbacks;
        WindowInput     inputs;
        WindowHandle    handle;
    };

    struct EventLoop
    {
        static void bind(Window& window);

        static void run();
    };

    using WSI = Window;

} // namespace lyra

#endif // LYRA_ENGINE_WINDOWING_WSITYPES_H
