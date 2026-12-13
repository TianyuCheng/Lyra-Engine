#pragma once

#ifndef LYRA_TESTS_COMMON_PATHS_H
#define LYRA_TESTS_COMMON_PATHS_H

#include <cstdlib>
#include <Lyra/Utilities/Path.h>

namespace lyra::test
{
    /**
     * @brief Resolve the repository root directory for test asset/shader loading.
     *
     * Prefers the LYRA_REPO_ROOT environment variable (set by testkit), falling
     * back to LYRA_SOURCE_DIR injected by CMake.
     */
    inline auto repo_root() -> Path
    {
        if (const char* env_root = std::getenv("LYRA_REPO_ROOT"); env_root != nullptr && env_root[0] != '\0') {
            return Path(env_root);
        }
#ifdef LYRA_SOURCE_DIR
        return Path(LYRA_SOURCE_DIR);
#else
        return fs::current_path();
#endif
    }

    /**
     * @brief Return the Engine/Assets directory path.
     */
    inline auto assets_dir() -> Path
    {
        return repo_root() / "Engine" / "Assets";
    }
} // namespace lyra::test

#endif // LYRA_TESTS_COMMON_PATHS_H
