#pragma once

#ifndef LYRA_ENGINE_UTILITIES_APPPATHS_H
#define LYRA_ENGINE_UTILITIES_APPPATHS_H

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{
    /**
     * @brief Returns the per-platform / XDG-compliant user cache directory for the application.
     *
     * - macOS:   `${XDG_CACHE_HOME}` if set, else `~/Library/Caches/<app_name>`
     * - Linux:   `${XDG_CACHE_HOME:-~/.cache}/<app_name>`
     * - Windows: `%LOCALAPPDATA%/<app_name>/Caches`
     */
    Path user_cache_dir(StringView app_name = "Lyra-Engine");

} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_APPPATHS_H
