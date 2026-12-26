#pragma once

#include <Lyra/Utilities/Path.h>

namespace lyra
{
    int run_cooker(const Path& executable, bool pack, int argc, const char* const argv[]);
} // namespace lyra
