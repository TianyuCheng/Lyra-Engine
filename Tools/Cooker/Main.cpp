#include <chrono>
#include <thread>
#include <cxxopts.hpp>

#include <Lyra/Lyra.hpp>
#include <Lyra/Runtime/Project.h>
#include <Lyra/FileSystem/VFSTypes.h>
#include <Lyra/JobSystem/JobScheduler.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

using namespace lyra;

static Path get_self_dir(const char* argv0)
{
    std::error_code ec;
#if defined(__APPLE__)
    uint size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size > 0) {
        String buf(size, '\0');
        if (_NSGetExecutablePath(buf.data(), &size) == 0) {
            return fs::weakly_canonical(Path(buf.c_str()), ec).parent_path();
        }
    }
#elif defined(_WIN32)
    wchar_t buf[MAX_PATH];
    DWORD   len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return fs::weakly_canonical(Path(buf), ec).parent_path();
    }
#elif defined(__linux__)
    auto p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec && !p.empty()) {
        return fs::weakly_canonical(p, ec).parent_path();
    }
#endif
    if (argv0 && argv0[0]) {
        return fs::weakly_canonical(Path(argv0), ec).parent_path();
    }
    return {};
}

static bool copy_directory_recursive(const Path& src, const Path& dst)
{
    if (!fs::exists(src) || !fs::is_directory(src)) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(dst, ec);
    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec) {
        spdlog::error("[Pack] Failed copying '{}' -> '{}': {}", src.string(), dst.string(), ec.message());
        return false;
    }
    return true;
}

static bool pack_directory_to_archive(FSPacker format, const Path& archive_path, const Vector<std::pair<String, Path>>& entries)
{
    std::error_code ec;
    fs::create_directories(archive_path.parent_path(), ec);
    if (fs::exists(archive_path)) {
        fs::remove(archive_path, ec);
    }

    FilePacker packer(format, archive_path.c_str());
    for (const auto& [vpath, os_path] : entries) {
        if (!fs::exists(os_path) || !fs::is_regular_file(os_path)) continue;
        if (auto res = packer.write(vpath.c_str(), os_path); !res) {
            spdlog::error("[Pack] Failed to add '{}' -> '{}': {}", os_path.string(), vpath, res.error());
            packer.destroy();
            return false;
        }
    }
    packer.destroy();
    spdlog::info("[Pack] Wrote archive '{}' ({} file(s))", archive_path.string(), entries.size());
    return true;
}

static bool pack_project(const Project& project, const Path& self_dir, const Path& out_dir_override, const String& format_name)
{
    const auto& manifest     = project.get_manifest();
    String      project_name = manifest.name.empty() ? project.get_root().filename().string() : manifest.name;
    Path        dist_dir     = out_dir_override.empty() ? (project.get_root() / "Dist" / project_name) : out_dir_override;

    std::error_code ec;
    fs::create_directories(dist_dir, ec);
    if (ec) {
        spdlog::error("[Pack] Failed to create output directory '{}': {}", dist_dir.string(), ec.message());
        return false;
    }

    spdlog::info("[Pack] Packaging '{}' into '{}' (format: {})", project_name, dist_dir.string(), format_name);

#if defined(_WIN32)
    const char* exe_ext = ".exe";
    const char* lib_ext = ".dll";
#elif defined(__APPLE__)
    const char* exe_ext = "";
    const char* lib_ext = ".dylib";
#else
    const char* exe_ext = "";
    const char* lib_ext = ".so";
#endif

    // 1. Stage player executable
    Path player_src = self_dir / (String("lyra-player") + exe_ext);
    if (!fs::exists(player_src)) {
        spdlog::error("[Pack] Could not locate lyra-player next to lyra-cooker: '{}'", player_src.string());
        return false;
    }
    Path player_dst = dist_dir / (project_name + exe_ext);
    fs::copy_file(player_src, player_dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        spdlog::error("[Pack] Failed to copy player executable: {}", ec.message());
        return false;
    }
    fs::permissions(player_dst, fs::status(player_src).permissions(), ec);
    spdlog::info("[Pack] Staged player: {}", player_dst.string());

    // 2. Stage runtime shared libraries, engine modules, AND project script plugins into lib/
#if defined(_WIN32)
    Path lib_dst = dist_dir;
#else
    Path lib_dst = dist_dir / "lib";
#endif
    fs::create_directories(lib_dst, ec);

    const Path lib_search_dirs[] = {
        self_dir,
        self_dir.parent_path() / "lib",
    };

    uint libs_copied = 0;
    for (const auto& dir : lib_search_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            auto p    = entry.path();
            auto name = p.filename().string();
            bool is_runtime_lib =
                (name.rfind("lyra-", 0) == 0 && p.extension() == lib_ext) ||
                (name.rfind("libslang", 0) == 0) ||
                (name.rfind("libgfx", 0) == 0) ||
                (name.rfind("slang", 0) == 0 && p.extension() == lib_ext) ||
                (name.rfind("gfx", 0) == 0 && p.extension() == lib_ext);
            if (!is_runtime_lib) continue;

            Path target = lib_dst / p.filename();
            fs::copy_file(p, target, fs::copy_options::overwrite_existing, ec);
            if (!ec) {
                ++libs_copied;
            }
        }
    }
    spdlog::info("[Pack] Staged {} runtime library/module file(s) into {}", libs_copied, lib_dst.string());

    // Merge project script plugins into lib/
    if (project.has_manifest() && !manifest.plugins.empty()) {
        for (const auto& entry : manifest.plugins) {
            Path p = entry.is_absolute() ? entry : (project.get_root() / entry);
            if (fs::exists(p)) {
                fs::copy_file(p, lib_dst / p.filename(), fs::copy_options::overwrite_existing, ec);
                spdlog::info("[Pack] Merged project plugin into lib/: {}", p.filename().string());
            } else {
                spdlog::warn("[Pack] Declared plugin missing: {}", p.string());
            }
        }
    } else {
        const Path plugin_dirs[] = {
            project.get_root() / "Build",
            project.get_root() / "Binaries",
        };
        for (const auto& dir : plugin_dirs) {
            if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
            for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
                if (ec || !entry.is_regular_file()) continue;
                auto p    = entry.path();
                auto name = p.filename().string();
                if (p.extension() != lib_ext) continue;
                if (name.rfind("lyra-", 0) == 0 || name.rfind("libslang", 0) == 0 || name.rfind("libgfx", 0) == 0) continue;
                if (p.string().find("CMakeFiles") != String::npos) continue;

                fs::copy_file(p, lib_dst / p.filename(), fs::copy_options::overwrite_existing, ec);
                spdlog::info("[Pack] Merged project plugin into lib/: {}", p.filename().string());
            }
        }
    }

    // 3. Stage manifest as lowercase project.toml (always external so users/launchers can tweak window/renderer)
    if (fs::exists(project.get_manifest_path())) {
        fs::copy_file(project.get_manifest_path(), dist_dir / "project.toml", fs::copy_options::overwrite_existing, ec);
    }

    // 4. Stage Engine/Assets (sys://) and project assets + Assets.toml (app://)
    if (format_name == "dir") {
        Path engine_assets_dst = dist_dir / "Engine" / "Assets";
        if (!copy_directory_recursive(project.get_engine_assets_root(), engine_assets_dst)) {
            spdlog::error("[Pack] Failed to stage Engine/Assets from '{}'", project.get_engine_assets_root().string());
            return false;
        }
        spdlog::info("[Pack] Staged Engine/Assets -> {}", engine_assets_dst.string());

        if (fs::exists(project.get_registry_path())) {
            fs::copy_file(project.get_registry_path(), dist_dir / "Assets.toml", fs::copy_options::overwrite_existing, ec);
        }
        if (fs::exists(project.get_caches_root())) {
            (void)copy_directory_recursive(project.get_caches_root(), dist_dir / "Caches");
        }
        if (fs::exists(project.get_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_assets_root(), ec)) {
                if (ec || !entry.is_regular_file()) continue;
                auto ext = entry.path().extension();
                if (ext != ".scene" && ext != ".toml" && ext != ".json") continue;
                Path rel    = fs::relative(entry.path(), project.get_assets_root(), ec);
                Path target = dist_dir / "Assets" / rel;
                fs::create_directories(target.parent_path(), ec);
                fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec);
            }
        }
    } else {
        FSPacker packer_fmt  = (format_name == "pak") ? FSPacker::PAK : FSPacker::ZIP;
        String   archive_ext = (format_name == "pak") ? ".pak" : ".zip";
        Path     packs_dir   = dist_dir / "packs";

        // Collect sys:// entries (full Engine/Assets tree: shaders, matshader, shading models, LUTs)
        Vector<std::pair<String, Path>> sys_entries;
        if (fs::exists(project.get_engine_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_engine_assets_root(), ec)) {
                if (ec || !entry.is_regular_file()) continue;
                Path rel = fs::relative(entry.path(), project.get_engine_assets_root(), ec);
                sys_entries.emplace_back(String("sys://") + rel.generic_string(), entry.path());
            }
        }
        if (!pack_directory_to_archive(packer_fmt, packs_dir / (String("sys") + archive_ext), sys_entries)) {
            return false;
        }

        // Collect app:// entries (Assets.toml + cooked Caches/ + raw .scene/.toml/.json)
        Vector<std::pair<String, Path>> app_entries;
        if (fs::exists(project.get_registry_path())) {
            app_entries.emplace_back("app://Assets.toml", project.get_registry_path());
        }
        if (fs::exists(project.get_caches_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_caches_root(), ec)) {
                if (ec || !entry.is_regular_file()) continue;
                Path rel = fs::relative(entry.path(), project.get_caches_root(), ec);
                // Skip editor-only imgui.ini
                if (rel.filename() == "imgui.ini") continue;
                app_entries.emplace_back(String("app://") + rel.generic_string(), entry.path());
            }
        }
        if (fs::exists(project.get_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_assets_root(), ec)) {
                if (ec || !entry.is_regular_file()) continue;
                auto ext = entry.path().extension();
                if (ext != ".scene" && ext != ".toml" && ext != ".json") continue;
                Path rel = fs::relative(entry.path(), project.get_assets_root(), ec);
                app_entries.emplace_back(String("app://") + rel.generic_string(), entry.path());
            }
        }
        if (!pack_directory_to_archive(packer_fmt, packs_dir / (String("app") + archive_ext), app_entries)) {
            return false;
        }
    }

    spdlog::info("[Pack] Done: {}", dist_dir.string());
    return true;
}

int main(int argc, const char* argv[])
{
    // clang-format off
    cxxopts::Options options("Lyra::Cooker", "Lyra engine offline asset cooker & release packager.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<std::filesystem::path>())
        ("force", "force reimport/cook of all assets")
        ("purge", "purge unused asset entries")
        ("file", "cook a single asset file (relative to Assets/ or absolute)", cxxopts::value<std::string>()->default_value(""))
        ("pack", "stage a standalone release distribution under Dist/<ProjectName>/")
        ("format", "archive format for --pack (zip, pak, dir)", cxxopts::value<std::string>()->default_value("zip"))
        ("o,out", "output directory override for --pack", cxxopts::value<std::string>()->default_value(""))
        ("h,help", "print usage")
    ;
    // clang-format on

    auto args = options.parse(argc, argv);
    if (args.count("help")) {
        spdlog::info("{}", options.help());
        return EXIT_SUCCESS;
    }

    Path project_root = args.count("project") ? args["project"].as<Path>() : fs::current_path();
    if (Project::find_manifest(project_root).empty()) {
        spdlog::error("Missing Project.toml (or project.toml) in '{}'. Pass -p <project_dir> or run from a Lyra project root.", project_root.string());
        return EXIT_FAILURE;
    }

    bool   force    = args.count("force") > 0;
    bool   purge    = args.count("purge") > 0;
    bool   do_pack  = args.count("pack") > 0;
    Path   single   = args["file"].as<std::string>();
    Path   out_dir  = args["out"].as<std::string>();
    String pack_fmt = args["format"].as<std::string>();

    ProjectConfig config;
    config.root                = project_root;
    config.create_missing_dirs = true;
    config.watch_assets        = false;
    config.argv0               = argc > 0 ? argv[0] : nullptr;

    Project project(config);

    // Initialize headless job scheduler for asynchronous AssetServer cooking
    JobScheduler::init(JobSystemDescriptor{});

    // Lightweight headless FileLoader (no Window / RHI / UILayer)
    FileLoader file_loader(FSLoader::NATIVE);
    (void)file_loader.mount("sys://", project.get_engine_caches_root(), 1);
    (void)file_loader.mount("sys://", project.get_engine_assets_root(), 0);
    (void)file_loader.mount("app://", project.get_caches_root(), 1);
    (void)file_loader.mount("app://", project.get_assets_root(), 0);

    AMSDescriptor ams_desc{};
    ams_desc.sys.assets_path = project.get_engine_assets_root().c_str();
    ams_desc.sys.caches_path = project.get_engine_caches_root().c_str();
    ams_desc.app.assets_path = project.get_assets_root().c_str();
    ams_desc.app.caches_path = project.get_caches_root().c_str();
    ams_desc.loader          = &file_loader;
    ams_desc.registry        = project.get_registry_path().c_str();
    ams_desc.watch           = false;

    uint failed_count = 0;

    {
        AssetServer ams(ams_desc);
        Project::register_default_assets(ams);

        if (!single.empty()) {
            auto [full_path, rel_path] = ams.resolve_asset_path(single);
            spdlog::info("[Cook] Cooking single asset: {}", rel_path.string());
            auto fut = ams.import_asset(rel_path, force);
            auto res = fut.get();
            if (!res) {
                spdlog::error("[Cook] Failed to cook '{}': {}", rel_path.string(), res.error());
                ++failed_count;
            }
            ams.poll_events();
        } else {
            spdlog::info("[Cook] Cooking project assets under '{}'", project.get_assets_root().string());
            ams.reimport_all(force);

            // Wait for background cook jobs while pumping main-thread events
            while (true) {
                ams.poll_events();
                auto stats = ams.get_pipeline_stats();
                if (stats.pending_count == 0) {
                    failed_count = stats.failed_count;
                    spdlog::info("[Cook] Completed: {} succeeded, {} failed", stats.completed_count, stats.failed_count);
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        }

        if (purge) {
            spdlog::info("[Cook] Purging unused assets");
            ams.purge();
        }

        ams.flush();
    }

    file_loader.destroy();
    JobScheduler::shutdown();

    if (failed_count > 0) {
        return EXIT_FAILURE;
    }

    if (do_pack) {
        if (pack_fmt != "zip" && pack_fmt != "dir") {
            spdlog::error("[Pack] Unsupported archive format '{}'. Supported formats are 'zip' and 'dir'.", pack_fmt);
            return EXIT_FAILURE;
        }
        Path self_dir = get_self_dir(argc > 0 ? argv[0] : nullptr);
        if (!pack_project(project, self_dir, out_dir, pack_fmt)) {
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}
