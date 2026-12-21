#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <unistd.h>
#elif defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

#ifndef LYRA_VERSION_STRING
#define LYRA_VERSION_STRING "0.1"
#endif

static fs::path get_executable_dir(const char* argv0)
{
    std::error_code ec;
#if defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        std::string buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            return fs::weakly_canonical(fs::path(buf.c_str()), ec).parent_path();
        }
    }
#elif defined(_WIN32)
    wchar_t buf[MAX_PATH];
    DWORD   len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return fs::weakly_canonical(fs::path(buf), ec).parent_path();
    }
#elif defined(__linux__)
    auto p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) {
        return fs::weakly_canonical(p, ec).parent_path();
    }
#endif
    if (argv0 && argv0[0]) {
        return fs::weakly_canonical(fs::path(argv0), ec).parent_path();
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
        "  cook     Run offline asset cooker (lyra-cooker)\n"
        "  pack     Cook and package a standalone release (lyra-cooker --pack)\n"
        "  help     Show this help message\n"
        "  version  Show Lyra Engine version\n");
}

static int dispatch(const fs::path& exe_dir, const std::string& tool_name, const std::vector<std::string>& extra_args, int argc, char* argv[])
{
#if defined(_WIN32)
    const char* ext = ".exe";
#else
    const char* ext = "";
#endif

    fs::path    sibling = exe_dir / (tool_name + ext);
    bool        use_abs = !exe_dir.empty() && fs::exists(sibling);
    std::string target  = use_abs ? sibling.string() : tool_name;

    std::vector<char*> child_argv;
    child_argv.reserve(static_cast<size_t>(argc) + extra_args.size() + 2);
    child_argv.push_back(target.data());
    for (const auto& arg : extra_args) {
        child_argv.push_back(const_cast<char*>(arg.c_str()));
    }
    for (int i = 2; i < argc; ++i) {
        child_argv.push_back(argv[i]);
    }
    child_argv.push_back(nullptr);

#if defined(_WIN32)
    intptr_t rc = use_abs ? _spawnv(_P_WAIT, target.c_str(), child_argv.data())
                          : _spawnvp(_P_WAIT, target.c_str(), child_argv.data());
    if (rc == -1) {
        std::fprintf(stderr, "lyra: failed to launch '%s'\n", target.c_str());
        return EXIT_FAILURE;
    }
    return static_cast<int>(rc);
#else
    if (use_abs) {
        execv(target.c_str(), child_argv.data());
    } else {
        execvp(target.c_str(), child_argv.data());
    }
    std::fprintf(stderr, "lyra: failed to launch '%s'\n", target.c_str());
    return EXIT_FAILURE;
#endif
}

int main(int argc, char* argv[])
{
    if (argc < 2) {
        print_usage();
        return EXIT_FAILURE;
    }

    std::string cmd = argv[1];
    if (cmd == "help" || cmd == "-h" || cmd == "--help") {
        print_usage();
        return EXIT_SUCCESS;
    }
    if (cmd == "version" || cmd == "-v" || cmd == "--version") {
        std::printf("Lyra-Engine %s\n", LYRA_VERSION_STRING);
        return EXIT_SUCCESS;
    }

    fs::path exe_dir = get_executable_dir(argc > 0 ? argv[0] : nullptr);

    if (cmd == "edit") {
        return dispatch(exe_dir, "lyra-editor", {}, argc, argv);
    }
    if (cmd == "play") {
        return dispatch(exe_dir, "lyra-player", {}, argc, argv);
    }
    if (cmd == "cook") {
        return dispatch(exe_dir, "lyra-cooker", {}, argc, argv);
    }
    if (cmd == "pack") {
        return dispatch(exe_dir, "lyra-cooker", {"--pack"}, argc, argv);
    }

    std::fprintf(stderr, "lyra: unknown command '%s'\n\n", cmd.c_str());
    print_usage();
    return EXIT_FAILURE;
}
