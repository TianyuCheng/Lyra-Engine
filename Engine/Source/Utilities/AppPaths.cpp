#include <cstdlib>

#include <Lyra/Utilities/AppPaths.h>

using namespace lyra;

Path lyra::user_cache_dir(StringView app_name)
{
    String name(app_name);
#if defined(_WIN32)
    if (const char* local_app_data = std::getenv("LOCALAPPDATA")) {
        return Path(local_app_data) / name / "Caches";
    }
    return fs::temp_directory_path() / name / "Caches";
#elif defined(__APPLE__)
    if (const char* xdg_cache = std::getenv("XDG_CACHE_HOME")) {
        if (*xdg_cache != '\0') {
            return Path(xdg_cache) / name;
        }
    }
    if (const char* home = std::getenv("HOME")) {
        return Path(home) / "Library" / "Caches" / name;
    }
    return fs::temp_directory_path() / name;
#else
    if (const char* xdg_cache = std::getenv("XDG_CACHE_HOME")) {
        if (*xdg_cache != '\0') {
            return Path(xdg_cache) / name;
        }
    }
    if (const char* home = std::getenv("HOME")) {
        return Path(home) / ".cache" / name;
    }
    return fs::temp_directory_path() / name;
#endif
}
