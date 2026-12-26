#pragma once

#include <Lyra/Runtime/AppAPI.h>

namespace lyra
{
    int run_configured_app(const AppAPI& api, AppLaunch launch);
    int run_app_plugin(const Path& library, const Path& root, int argc, const char* argv[]);
} // namespace lyra
