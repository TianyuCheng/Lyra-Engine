#include <cctype>
#include <thread>
#include <fstream>
#include <cxxopts.hpp>
#include <absl/cleanup/cleanup.h>

#include "Cooker.h"
#include <Lyra/Assets.hpp>
#include <Lyra/FileSystem.hpp>
#include <Lyra/Runtime/Project.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/JobSystem/JobScheduler.h>

using namespace lyra;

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

static Path package_resources_dir(const Path& dist_dir)
{
#if defined(__APPLE__)
    return dist_dir / "Contents" / "Resources";
#else
    return dist_dir;
#endif
}

#if defined(__APPLE__)
static String escape_xml(StringView text)
{
    String out;
    out.reserve(text.size());
    for (char ch : text) {
        switch (ch) {
            case '&':
                out += "&amp;";
                break;
            case '<':
                out += "&lt;";
                break;
            case '>':
                out += "&gt;";
                break;
            case '"':
                out += "&quot;";
                break;
            case '\'':
                out += "&apos;";
                break;
            default:
                out.push_back(ch);
                break;
        }
    }
    return out;
}

static String make_bundle_identifier(StringView project_name)
{
    String slug;
    slug.reserve(project_name.size());
    bool prev_dash = false;
    for (unsigned char ch : project_name) {
        if (std::isalnum(ch) || ch == '.') {
            slug.push_back(static_cast<char>(ch));
            prev_dash = false;
        } else if (!prev_dash && !slug.empty()) {
            slug.push_back('-');
            prev_dash = true;
        }
    }
    while (!slug.empty() && (slug.back() == '-' || slug.back() == '.')) {
        slug.pop_back();
    }
    if (slug.empty()) slug = "app";
    return "com.lyraengine." + slug;
}

static bool write_macos_info_plist(const Path& contents_dir, const String& project_name, const TOML& manifest_doc)
{
    String bundle_id;
    String version = "0.1.0";
    if (auto project_tbl = manifest_doc["project"].as_table()) {
        if (auto v = (*project_tbl)["bundle_id"].value<String>(); v && !v->empty()) {
            bundle_id = *v;
        }
        if (auto v = (*project_tbl)["version"].value<String>(); v && !v->empty()) {
            version = *v;
        }
    }
    if (bundle_id.empty()) {
        bundle_id = make_bundle_identifier(project_name);
    }

    const auto escaped_name      = escape_xml(project_name);
    const auto escaped_bundle_id = escape_xml(bundle_id);
    const auto escaped_version   = escape_xml(version);

    std::ofstream plist(contents_dir / "Info.plist");
    plist << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
          << "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
          << "<plist version=\"1.0\">\n"
          << "<dict>\n"
          << "  <key>CFBundleDevelopmentRegion</key>\n"
          << "  <string>en</string>\n"
          << "  <key>CFBundleDisplayName</key>\n"
          << "  <string>" << escaped_name << "</string>\n"
          << "  <key>CFBundleExecutable</key>\n"
          << "  <string>" << escaped_name << "</string>\n"
          << "  <key>CFBundleIdentifier</key>\n"
          << "  <string>" << escaped_bundle_id << "</string>\n"
          << "  <key>CFBundleInfoDictionaryVersion</key>\n"
          << "  <string>6.0</string>\n"
          << "  <key>CFBundleName</key>\n"
          << "  <string>" << escaped_name << "</string>\n"
          << "  <key>CFBundlePackageType</key>\n"
          << "  <string>APPL</string>\n"
          << "  <key>CFBundleShortVersionString</key>\n"
          << "  <string>" << escaped_version << "</string>\n"
          << "  <key>CFBundleVersion</key>\n"
          << "  <string>" << escaped_version << "</string>\n"
          << "  <key>NSHighResolutionCapable</key>\n"
          << "  <true/>\n"
          << "  <key>NSSupportsAutomaticGraphicsSwitching</key>\n"
          << "  <true/>\n"
          << "</dict>\n"
          << "</plist>\n";
    plist.close();
    if (!plist) {
        spdlog::error("[Pack] Failed to write Info.plist");
        return false;
    }
    return true;
}
#endif

static bool stage_package(const Project& project, const Path& executable, const Path& dist_dir, const String& project_name, const String& format_name)
{
    const auto&     manifest = project.get_manifest();
    std::error_code ec;
#if defined(_WIN32)
    const char* exe_ext      = ".exe";
    const char* lib_ext      = ".dll";
    const Path  player_dst   = dist_dir / (project_name + exe_ext);
    const Path  lib_dst      = dist_dir;
    const Path  resource_dst = dist_dir;
#elif defined(__APPLE__)
    const char* lib_ext      = ".dylib";
    const Path  contents_dst = dist_dir / "Contents";
    const Path  player_dst   = contents_dst / "MacOS" / project_name;
    const Path  lib_dst      = contents_dst / "Frameworks";
    const Path  resource_dst = contents_dst / "Resources";
#else
    const char* exe_ext      = "";
    const char* lib_ext      = ".so";
    const Path  player_dst   = dist_dir / (project_name + exe_ext);
    const Path  lib_dst      = dist_dir / "lib";
    const Path  resource_dst = dist_dir;
#endif

    // stage this host even if the CLI binary has been renamed
    const auto self_dir = executable.parent_path();
    fs::create_directories(player_dst.parent_path(), ec);
    fs::create_directories(lib_dst, ec);
    fs::create_directories(resource_dst, ec);
    if (ec) {
        spdlog::error("[Pack] Failed to create package directories: {}", ec.message());
        return false;
    }

    fs::copy_file(executable, player_dst, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        spdlog::error("[Pack] Failed to copy player executable: {}", ec.message());
        return false;
    }
    fs::permissions(player_dst, fs::status(executable).permissions());
    spdlog::info("[Pack] Staged player: {}", player_dst.string());

    // 2. Stage runtime shared libraries, engine modules, AND project script plugins into lib_dst
    const Path lib_search_dirs[] = {
        self_dir,
        self_dir.parent_path() / "lib",
    };

    bool player_copied = false;
    bool engine_copied = false;
    uint libs_copied   = 0;
    for (const auto& dir : lib_search_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
        for (const auto& entry : fs::directory_iterator(dir)) {
            if (!entry.is_regular_file()) continue;
            auto p    = entry.path();
            auto name = p.filename().string();
#if defined(_WIN32)
            // On Windows, third-party runtime DLLs (e.g. from vcpkg) are copied beside the executables.
            bool is_runtime_lib = (p.extension() == lib_ext);
#else
            bool is_runtime_lib =
                (name.rfind("lyra-", 0) == 0 && p.extension() == lib_ext) ||
                (name.rfind("libslang", 0) == 0) ||
                (name.rfind("libgfx", 0) == 0) ||
                (name.rfind("slang", 0) == 0 && p.extension() == lib_ext) ||
                (name.rfind("gfx", 0) == 0 && p.extension() == lib_ext);
#endif
            if (!is_runtime_lib || name.starts_with("lyra-editor")) continue;

            Path target = lib_dst / p.filename();
            fs::copy_file(p, target, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                spdlog::error("[Pack] Failed to stage {}: {}", name, ec.message());
                return false;
            }
            if (name == String("lyra-player") + lib_ext) player_copied = true;
            if (name == String("lyra-engine") + lib_ext) engine_copied = true;
            ++libs_copied;
        }
    }
    spdlog::info("[Pack] Staged {} runtime library/module file(s) into {}", libs_copied, lib_dst.string());

    if (!player_copied || !engine_copied) {
        spdlog::error("[Pack] Missing lyra-player or lyra-engine");
        return false;
    }

    // record the actual locations of packaged scripts, including Windows DLLs and macOS Frameworks
    toml::array scripts;
    auto        stage_script = [&](const Path& source) {
        auto target = lib_dst / source.filename();
        if (fs::exists(target)) {
            spdlog::error("[Pack] Plugin '{}' conflicts with an already staged file '{}'", source.string(), target.string());
            return false;
        }
        fs::copy_file(source, target, ec);
        if (ec) {
            spdlog::error("[Pack] Failed to stage {}: {}", source.string(), ec.message());
            return false;
        }
        scripts.push_back(target.lexically_relative(resource_dst).generic_string());
        return true;
    };
    if (!manifest.plugins.empty()) {
        for (const auto& entry : manifest.plugins) {
            if (!stage_script(project.get_root() / entry)) return false;
        }
    } else {
        const Path plugin_dirs[] = {
            project.get_root() / "Build",
            project.get_root() / "Binaries",
        };
        for (const auto& dir : plugin_dirs) {
            if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
            for (const auto& entry : fs::recursive_directory_iterator(dir)) {
                if (!entry.is_regular_file()) continue;
                auto p    = entry.path();
                auto name = p.filename().string();
                if (p.extension() != lib_ext) continue;
                if (name.rfind("lyra-", 0) == 0 || name.rfind("libslang", 0) == 0 || name.rfind("libgfx", 0) == 0) continue;
                if (p.string().find("CMakeFiles") != String::npos) continue;

                if (!stage_script(p)) return false;
            }
        }
    }

    TOML doc;
    try {
        doc = toml::parse_file(project.get_manifest_path().string());
    } catch (const toml::parse_error& error) {
        spdlog::error("[Pack] Invalid manifest: {}", error.what());
        return false;
    }
    if (!scripts.empty()) {
        auto plugins = doc.emplace("plugins", toml::table{}).first->second.as_table();
        if (!plugins) return false;
        plugins->insert_or_assign("paths", std::move(scripts));
    }
    std::ofstream output(resource_dst / "project.toml");
    output << doc;
    output.close();
    if (!output) return false;

    // 4. Stage Engine/Assets (sys://) and project assets + Assets.toml (app://)
    if (format_name == "dir") {
        Path engine_assets_dst = resource_dst / "Engine" / "Assets";
        if (!copy_directory_recursive(project.get_engine_assets_root(), engine_assets_dst)) {
            spdlog::error("[Pack] Failed to stage Engine/Assets from '{}'", project.get_engine_assets_root().string());
            return false;
        }
        spdlog::info("[Pack] Staged Engine/Assets -> {}", engine_assets_dst.string());

        if (fs::exists(project.get_registry_path())) {
            fs::copy_file(project.get_registry_path(), resource_dst / "Assets.toml", fs::copy_options::overwrite_existing, ec);
            if (ec) return false;
        }
        if (fs::exists(project.get_caches_root())) {
            if (!copy_directory_recursive(project.get_caches_root(), resource_dst / "Caches")) return false;
        }
        if (fs::exists(project.get_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_assets_root())) {
                if (!entry.is_regular_file()) continue;
                auto ext = entry.path().extension();
                if (ext != ".scene" && ext != ".toml" && ext != ".json") continue;
                Path rel    = fs::relative(entry.path(), project.get_assets_root(), ec);
                Path target = resource_dst / "Assets" / rel;
                fs::create_directories(target.parent_path(), ec);
                fs::copy_file(entry.path(), target, fs::copy_options::overwrite_existing, ec);
                if (ec) return false;
            }
        }
    } else {
        FSPacker packer_fmt  = (format_name == "pak") ? FSPacker::PAK : FSPacker::ZIP;
        String   archive_ext = (format_name == "pak") ? ".pak" : ".zip";
        Path     packs_dir   = resource_dst / "packs";

        // Collect sys:// entries (full Engine/Assets tree: shaders, matshader, shading models, LUTs)
        Vector<std::pair<String, Path>> sys_entries;
        if (fs::exists(project.get_engine_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_engine_assets_root())) {
                if (!entry.is_regular_file()) continue;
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
            for (const auto& entry : fs::recursive_directory_iterator(project.get_caches_root())) {
                if (!entry.is_regular_file()) continue;
                Path rel = fs::relative(entry.path(), project.get_caches_root(), ec);
                // Skip editor-only imgui.ini
                if (rel.filename() == "imgui.ini") continue;
                app_entries.emplace_back(String("app://") + rel.generic_string(), entry.path());
            }
        }
        if (fs::exists(project.get_assets_root())) {
            for (const auto& entry : fs::recursive_directory_iterator(project.get_assets_root())) {
                if (!entry.is_regular_file()) continue;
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

#if defined(__APPLE__)
    if (!write_macos_info_plist(contents_dst, project_name, doc)) {
        return false;
    }
#endif

    std::ofstream marker(resource_dst / "lyra.package.toml");
    marker << "version = 1\n";
    marker.close();
    return bool(marker);
}

static bool pack_project(const Project& project, const Path& executable, const Path& out_dir_override, const String& format_name)
{
    if (!project.has_manifest()) return false;
    auto name = project.get_manifest().name;
    if (name.empty()) name = fs::canonical(project.get_root()).filename().string();
    if (name.empty() || name == "." || name == ".." || Path(name).has_parent_path() || Path(name).has_root_path()) {
        spdlog::error("[Pack] Invalid package name '{}'", name);
        return false;
    }

#if defined(__APPLE__)
    auto dist_dir = out_dir_override.empty() ? project.get_root() / "Dist" / (name + ".app") : out_dir_override;
#else
    auto dist_dir = out_dir_override.empty() ? project.get_root() / "Dist" / name : out_dir_override;
#endif
    dist_dir = fs::absolute(dist_dir).lexically_normal();
    if (!dist_dir.has_filename()) dist_dir = dist_dir.parent_path();
#if defined(__APPLE__)
    if (dist_dir.extension() != ".app") dist_dir += ".app";
#endif
    const auto destination = fs::weakly_canonical(dist_dir);
    for (const auto& source : {project.get_assets_root(), project.get_caches_root(), project.get_engine_assets_root()}) {
        const auto relative = destination.lexically_relative(fs::weakly_canonical(source));
        if (!relative.empty() && *relative.begin() != "..") {
            spdlog::error("[Pack] Output cannot be inside '{}'", source.string());
            return false;
        }
    }

    // Reserve a sibling on the same filesystem. Concurrent packers must not share it.
    auto work = dist_dir;
    work += ".packing";
    fs::create_directories(dist_dir.parent_path());
    if (!fs::create_directory(work)) {
        spdlog::error("[Pack] Staging directory already exists: {}", work.string());
        return false;
    }
    const auto    staged  = work / "new";
    const auto    backup  = work / "previous";
    absl::Cleanup cleanup = [&] {
        std::error_code ec;
        fs::remove_all(staged, ec);
        fs::remove(work, ec); // Keep any backup if rollback failed.
    };
    // Check ownership after acquiring the staging directory and before copying.
    const bool replacing = fs::exists(dist_dir);
    if (fs::is_symlink(dist_dir) || (replacing && !fs::is_directory(dist_dir))) {
        spdlog::error("[Pack] Expected a directory at '{}'", dist_dir.string());
        return false;
    }
    if (replacing && !fs::is_empty(dist_dir)) {
        const auto resources = package_resources_dir(dist_dir);
        const auto marker    = resources / "lyra.package.toml";
        if (!fs::is_regular_file(marker) || !fs::is_regular_file(resources / "project.toml") ||
            toml::parse_file(marker.string())["version"].value_or(0) != 1) {
            spdlog::error("[Pack] Refusing to replace a non-package directory '{}'", dist_dir.string());
            return false;
        }
        for (const auto& input : {project.get_root(), executable}) {
            const auto relative = fs::canonical(input).lexically_relative(destination);
            if (!relative.empty() && *relative.begin() != "..") {
                spdlog::error("[Pack] Output contains an input '{}'", input.string());
                return false;
            }
        }
    }
    fs::create_directory(staged);
    spdlog::info("[Pack] Packaging '{}' into '{}' (format: {})", name, dist_dir.string(), format_name);
    if (!stage_package(project, executable, staged, name, format_name)) return false;

    if (replacing) fs::rename(dist_dir, backup);
    std::error_code ec;
    fs::rename(staged, dist_dir, ec);
    if (ec) {
        spdlog::error("[Pack] Failed to publish '{}': {}", dist_dir.string(), ec.message());
        if (replacing) {
            fs::rename(backup, dist_dir, ec);
            if (ec) spdlog::error("[Pack] Restore previous package from '{}': {}", backup.string(), ec.message());
        }
        return false;
    }
    if (replacing) {
        fs::remove_all(backup, ec);
        if (ec) spdlog::warn("[Pack] Could not remove previous package '{}': {}", backup.string(), ec.message());
    }
    spdlog::info("[Pack] Done: {}", dist_dir.string());
    return true;
}

int lyra::run_cooker(const Path& executable, bool pack, int argc, const char* const argv[])
{
    // clang-format off
    cxxopts::Options options(pack ? "lyra pack" : "lyra cook", "Lyra engine offline asset cooker & release packager.");
    options.add_options()
        ("p,project", "project root directory (defaults to current directory)", cxxopts::value<Path>())
        ("force", "force reimport/cook of all assets")
        ("purge", "purge unused asset entries")
        ("file", "cook a single asset file (relative to Assets/ or absolute)", cxxopts::value<String>()->default_value(""))
        ("pack", "stage a standalone release distribution under Dist/<ProjectName>/")
        ("format", "package format (zip or dir)", cxxopts::value<String>()->default_value("zip"))
        ("o,out", "output directory override for --pack", cxxopts::value<String>()->default_value(""))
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
    bool   do_pack  = pack || args.count("pack") > 0;
    Path   single   = args["file"].as<String>();
    Path   out_dir  = args["out"].as<String>();
    String pack_fmt = args["format"].as<String>();

    const auto    argv0 = executable.string();
    ProjectConfig config;
    config.root                = project_root;
    config.create_missing_dirs = true;
    config.watch_assets        = false;
    config.argv0               = argv0.c_str();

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
        if (!pack_project(project, executable, out_dir, pack_fmt)) {
            return EXIT_FAILURE;
        }
    }

    return EXIT_SUCCESS;
}
