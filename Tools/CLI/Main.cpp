#include "Cooker.h"
#include "AppHost.h"
#include <Lyra/Utilities/Config.h>

#include <cstdio>
#include <cstdlib>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace lyra;

#ifndef LYRA_VERSION_STRING
#define LYRA_VERSION_STRING "0.1"
#endif

static Path get_executable_path(const char* argv0)
{
    std::error_code ec;
#if defined(__APPLE__)
    uint size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        String buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            return fs::weakly_canonical(Path(buf.c_str()), ec);
        }
    }
#elif defined(_WIN32)
    wchar_t buf[MAX_PATH];
    DWORD   len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return fs::weakly_canonical(Path(buf), ec);
    }
#elif defined(__linux__)
    auto p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) {
        return fs::weakly_canonical(p, ec);
    }
#endif
    if (argv0 && argv0[0]) {
        return fs::weakly_canonical(Path(argv0), ec);
    }
    return {};
}

static void print_usage()
{
    std::printf(
        "Usage: lyra <command> [args...]\n"
        "\n"
        "Commands:\n"
        "  edit     Launch lyra-editor (defaults to current directory)\n"
        "  play     Launch lyra-player (defaults to current directory)\n"
        "  cook     Cook project assets offline\n"
        "  pack     Cook and package a standalone release\n"
        "  help     Show this help message\n"
        "  version  Show Lyra Engine version\n");
}

int main(int argc, char* argv[])
{
    const auto executable = get_executable_path(argc > 0 ? argv[0] : nullptr);
    const auto exe_dir    = executable.parent_path();
    const auto marker     = exe_dir / "lyra.package.toml";
    if (fs::exists(marker)) {
        try {
            auto package = toml::parse_file(marker.string());
            if (package["version"].value_or(0) != 1) {
                std::fprintf(stderr, "Unsupported package version\n");
                return EXIT_FAILURE;
            }
        } catch (const toml::parse_error& error) {
            std::fprintf(stderr, "Invalid package marker: %s\n", error.what());
            return EXIT_FAILURE;
        }
#if defined(_WIN32)
        auto dir = exe_dir;
#else
        auto dir = exe_dir / "lib";
#endif
        Vector<CString> args(argv, argv + argc + 1);
        return lyra::run_app_plugin(dir / "lyra-player", exe_dir, argc, args.data());
    }

    if (argc < 2) {
        print_usage();
        return EXIT_FAILURE;
    }

    String cmd = argv[1];
    if (cmd == "help" || cmd == "-h" || cmd == "--help") {
        print_usage();
        return EXIT_SUCCESS;
    }
    if (cmd == "version" || cmd == "-v" || cmd == "--version") {
        std::printf("Lyra-Engine %s\n", LYRA_VERSION_STRING);
        return EXIT_SUCCESS;
    }

    if (cmd == "edit" || cmd == "play") {
        const auto name = cmd == "edit" ? "lyra-editor" : "lyra-player";
        auto       dir  = exe_dir;
#if !defined(_WIN32)
#if defined(__APPLE__)
        constexpr auto suffix = ".dylib";
#else
        constexpr auto suffix = ".so";
#endif
        if (!fs::exists(dir / (String(name) + suffix))) dir = exe_dir.parent_path() / "lib";
#endif
        Vector<CString> args(argv + 1, argv + argc + 1);
        args[0] = argv[0];
        return lyra::run_app_plugin(dir / name, fs::current_path(), argc - 1, args.data());
    }
    if (cmd == "cook" || cmd == "pack") {
        try {
            return lyra::run_cooker(executable, cmd == "pack", argc - 1, argv + 1);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "lyra %s: %s\n", cmd.c_str(), error.what());
            return EXIT_FAILURE;
        }
    }

    std::fprintf(stderr, "lyra: unknown command '%s'\n\n", cmd.c_str());
    print_usage();
    return EXIT_FAILURE;
}
