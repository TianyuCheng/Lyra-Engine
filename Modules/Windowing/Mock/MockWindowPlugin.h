#pragma once

#ifndef LYRA_MODULES_WINDOWING_MOCK_MOCKWINDOWPLUGIN_H
#define LYRA_MODULES_WINDOWING_MOCK_MOCKWINDOWPLUGIN_H

#include <Lyra/Windowing/WSIAPI.h>
#include <Lyra/Windowing/WSIMock.h>

namespace lyra::mockwindow
{
    void prepare();
    void cleanup();
    auto create() -> WindowAPI;
} // namespace lyra::mockwindow

#endif // LYRA_MODULES_WINDOWING_MOCK_MOCKWINDOWPLUGIN_H
