#pragma once

#ifndef LYRA_ENGINE_WINDOWING_WSIUTILS_H
#define LYRA_ENGINE_WINDOWING_WSIUTILS_H

#include <Lyra/Windowing/WSIEnums.h>

#include <Lyra/Utilities/BitFlags.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    struct Window;

    using WindowFlags                  = BitFlags<WindowFlag>;
    using WindowCallback               = Delegate<void(WindowEvent)>;
    using WindowDelegate               = Delegate<void(const Window&)>;
    using WindowCloseRequestedCallback = Delegate<bool()>;

    struct WindowCallbacks
    {
        Vector<WindowDelegate> start;
        Vector<WindowDelegate> close;
        Vector<WindowDelegate> timer;
        Vector<WindowDelegate> update;
        Vector<WindowDelegate> render;
        Vector<WindowDelegate> resize;
    };

    struct MonitorInfo
    {
        int   monitor_pos_x;
        int   monitor_pos_y;
        uint  monitor_width;
        uint  monitor_height;
        int   workarea_pos_x;
        int   workarea_pos_y;
        uint  workarea_width;
        uint  workarea_height;
        float dpi_scale_x;
        float dpi_scale_y;
    };

    struct WindowHandle
    {
        void* window = nullptr;
        void* native = nullptr;

        FORCE_INLINE bool valid() const { return window != nullptr; }
    };

} // namespace lyra

#endif // LYRA_ENGINE_WINDOWING_WSIUTILS_H
