
#include <Lyra/Runtime/Project.h>
#include <Lyra/Scripting/ScriptTypes.h>
#include <Lyra/Scripting/ScriptRegistry.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Assets/Format/JsonAsset.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/TextAsset.h>
#include <Lyra/Assets/Format/TomlAsset.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/SceneAsset.h>
#include <Lyra/Assets/Format/TextureAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/AppPaths.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

using namespace lyra;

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
        return fs::weakly_canonical(fs::path(argv0), ec);
    }
    return {};
}

static String to_lower_copy(StringView view)
{
    String out(view);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

RHIBackend lyra::default_rhi_backend()
{
#if defined(__APPLE__)
    return RHIBackend::METAL;
#elif defined(_WIN32)
    return RHIBackend::D3D12;
#else
    return RHIBackend::VULKAN;
#endif
}

RHIBackend lyra::parse_rhi_backend(StringView name)
{
    auto lower = to_lower_copy(name);
    if (lower == "d3d12") {
        return RHIBackend::D3D12;
    }
    if (lower == "metal") {
        return RHIBackend::METAL;
    }
    if (lower == "vulkan") {
        return RHIBackend::VULKAN;
    }
    spdlog::warn("Unknown graphics API '{}', defaulting to vulkan", name);
    return RHIBackend::VULKAN;
}

RendererBackend lyra::parse_renderer_backend(StringView name)
{
    if (auto parsed = to_renderer_backend(name)) {
        return *parsed;
    }
    auto lower = to_lower_copy(name);
    if (lower == "pathtracer" || lower == "path_tracer") {
        return RendererBackend::PATH_TRACER;
    }
    if (lower == "deferred") {
        return RendererBackend::DEFERRED;
    }
    if (lower == "forward") {
        return RendererBackend::FORWARD;
    }
    spdlog::warn("Unknown renderer backend '{}', defaulting to forward", name);
    return RendererBackend::FORWARD;
}

Path Project::resolve_engine_assets_dir(const char* argv0)
{
    // 1. Portable release bundle next to the running executable (e.g. Dist/<Game>/Engine/Assets or <Game>.app/Contents/Resources/Engine/Assets)
    auto exe_path = get_executable_path(argv0);
    auto exe_dir  = exe_path.parent_path();
    if (!exe_dir.empty()) {
        auto bundle_assets = exe_dir / "Engine" / "Assets";
        if (fs::exists(bundle_assets)) {
            return bundle_assets;
        }
#if defined(__APPLE__)
        if (exe_dir.filename() == "MacOS") {
            auto app_bundle_assets = exe_dir.parent_path() / "Resources" / "Engine" / "Assets";
            if (fs::exists(app_bundle_assets)) {
                return app_bundle_assets;
            }
        }
#endif
    }

    // 2. Installed SDK relative to the real executable (works even when invoked via PATH)
    if (!exe_dir.empty()) {
        auto sdk_assets = exe_dir.parent_path() / "share" / "Lyra-Engine" / "Assets";
        if (fs::exists(sdk_assets)) {
            return sdk_assets;
        }
        auto fw_assets = exe_dir.parent_path() / "Frameworks" / "Lyra.framework" / "Resources" / "Assets";
        if (fs::exists(fw_assets)) {
            return fw_assets;
        }
    }

    // 3. In-tree development repo relative to the executable (works from any CWD)
    if (!exe_dir.empty()) {
        Path probe = exe_dir;
        for (int i = 0; i < 6; ++i) {
            Path parent = probe.parent_path();
            if (parent == probe || parent.empty()) break;
            auto candidate = parent / "Engine" / "Assets";
            if (fs::exists(candidate)) {
                return candidate;
            }
            probe = parent;
        }
    }

    // 4. Fallback: git root of current working directory
    if (auto root = git_root()) {
        auto in_tree = *root / "Engine" / "Assets";
        if (fs::exists(in_tree)) {
            return in_tree;
        }
    }

    return Path("Engine/Assets");
}

void Project::register_default_assets(AssetServer& ams)
{
    ams.register_asset<TextAsset>();
    ams.register_asset<JsonAsset>();
    ams.register_asset<TomlAsset>();
    ams.register_asset<MeshAsset>();
    ams.register_asset<MaterialAsset>();
    ams.register_asset<SceneAsset>();

    // texture asset cookers
    ams.register_asset<TextureAsset>();
    ams.register_asset<TextureAsset, TextureAsset::stb>();
    ams.register_asset<TextureAsset, TextureAsset::exr>();
    ams.register_asset<TextureAsset, TextureAsset::dds>();
    ams.register_asset<TextureAsset, TextureAsset::ktx>();

    // model asset cookers
    ams.register_asset<ModelAsset>();
    ams.register_asset<ModelAsset, ModelAsset::stl>();
    ams.register_asset<ModelAsset, ModelAsset::obj>();
    ams.register_asset<ModelAsset, ModelAsset::gltf>();
}

Path Project::find_manifest(const Path& root)
{
    Path capitalized = root / "Project.toml";
    if (fs::exists(capitalized)) {
        return capitalized;
    }
    Path lowercase = root / "project.toml";
    if (fs::exists(lowercase)) {
        return lowercase;
    }
    return {};
}

Result<ProjectManifest> Project::read_manifest(const Path& path)
{
    if (!fs::exists(path)) {
        return make_unexpected("Manifest file does not exist: " + path.string());
    }

    toml::table doc;
    try {
        doc = toml::parse_file(path.string());
    } catch (const toml::parse_error& err) {
        return make_unexpected("Failed to parse Project.toml: " + String(err.description()));
    }

    ProjectManifest m;

    if (auto project_tbl = doc["project"].as_table()) {
        if (auto v = (*project_tbl)["name"].value<String>()) {
            m.name = *v;
        }
        if (auto v = (*project_tbl)["startup_scene"].value<String>()) {
            m.startup_scene = Path(*v);
        }
    }

    if (auto window_tbl = doc["window"].as_table()) {
        if (auto v = (*window_tbl)["width"].value<int64_t>(); v && *v > 0) {
            m.window_width = static_cast<uint>(*v);
        }
        if (auto v = (*window_tbl)["height"].value<int64_t>(); v && *v > 0) {
            m.window_height = static_cast<uint>(*v);
        }
        if (auto v = (*window_tbl)["maximized"].value<bool>()) {
            m.maximized = *v;
        }
        if (auto v = (*window_tbl)["fullscreen"].value<bool>()) {
            m.fullscreen = *v;
        }
    }

    if (auto rendering_tbl = doc["rendering"].as_table()) {
        if (auto v = (*rendering_tbl)["gfxapi"].value<String>()) {
            m.rhi_backend = parse_rhi_backend(*v);
        }
        if (auto v = (*rendering_tbl)["renderer"].value<String>()) {
            m.renderer_backend = parse_renderer_backend(*v);
        }
    }

    if (auto plugins_tbl = doc["plugins"].as_table()) {
        if (auto arr = (*plugins_tbl)["paths"].as_array()) {
            for (const auto& elem : *arr) {
                if (auto v = elem.value<String>(); v && !v->empty()) {
                    m.plugins.push_back(Path(*v));
                }
            }
        }
    }

    return m;
}

bool Project::load_manifest(const Path& path)
{
    Path target     = path.empty() ? find_manifest(config.root) : path;
    manifest_path   = target.empty() ? (config.root / "Project.toml") : target;
    manifest_loaded = false;

    if (target.empty() || !fs::exists(target)) {
        return false;
    }

    auto parsed = read_manifest(target);
    if (!parsed) {
        spdlog::warn("[Project] {}", parsed.error());
        return false;
    }

    manifest        = std::move(*parsed);
    manifest_loaded = true;
    spdlog::info("[Project] Loaded manifest: {}", target.string());
    return true;
}

void ProjectConfig::apply_manifest(const ProjectManifest& manifest)
{
    if (manifest.window_width) window_width = *manifest.window_width;
    if (manifest.window_height) window_height = *manifest.window_height;
    if (manifest.maximized) maximized = *manifest.maximized;
    if (manifest.fullscreen) fullscreen = *manifest.fullscreen;
    if (manifest.rhi_backend) rhi_backend = *manifest.rhi_backend;
    if (manifest.renderer_backend) renderer_backend = *manifest.renderer_backend;
}

Project::Project(const ProjectConfig& config)
    : Project(config, Path(), ProjectManifest())
{
    // use automatic manifest discovery
}

Project::Project(const ProjectConfig& config, const Path& path, ProjectManifest parsed)
    : config(config), manifest(std::move(parsed))
{
    manifest_path      = this->config.root / "Project.toml";
    assets_root        = this->config.root / "Assets";
    caches_root        = this->config.root / "Caches";
    registry_path      = this->config.root / "Assets.toml";
    engine_assets_root = resolve_engine_assets_dir(this->config.argv0);
    engine_caches_root = user_cache_dir("Lyra-Engine") / "Engine";

    if (this->config.create_missing_dirs) {
        if (!fs::exists(this->config.root))
            fs::create_directories(this->config.root);
        if (!fs::exists(assets_root))
            fs::create_directories(assets_root);
        if (!fs::exists(caches_root))
            fs::create_directories(caches_root);
        if (!fs::exists(engine_caches_root))
            fs::create_directories(engine_caches_root);
    } else if (!fs::exists(engine_caches_root)) {
        fs::create_directories(engine_caches_root);
    }

    // Ensure built-in shading models are registered even when launched outside the repo
    ShadingModelRegistry::register_directory(engine_assets_root / "Shading");
    spdlog::info("[Project] Engine assets: {}", engine_assets_root.string());

    // Automatically parse <project_root>/Project.toml if present
    if (path.empty()) {
        (void)load_manifest();
    } else {
        manifest_path   = path;
        manifest_loaded = true;
    }

    // Detect packed archives for release distributions (packs/app.zip, packs/sys.zip)
    auto exe_dir      = get_executable_path(this->config.argv0).parent_path();
    auto find_archive = [&](StringView name) -> Path {
        Path rel = Path("packs") / name;
        if (fs::exists(this->config.root / rel)) return this->config.root / rel;
        if (!exe_dir.empty() && fs::exists(exe_dir / rel)) return exe_dir / rel;
        return {};
    };
    packed_app_archive = find_archive("app.zip");
    packed_sys_archive = find_archive("sys.zip");
}

Project::~Project()
{
    script_layer.reset();
    scene_layer.reset();
    render_layer.reset();
    input_layer.reset();
    timing_layer.reset();
    asset_layer.reset();
    unload_plugins();
}

void Project::configure_app(AppDescriptor& desc) const
{
    desc.with_window_backend(config.window_backend);
    desc.with_title(config.title.c_str());
    desc.with_window_extent(config.window_width, config.window_height);
    if (config.maximized) {
        desc.with_window_maximized();
    }
    if (config.fullscreen) {
        desc.with_fullscreen(true);
    }
    desc.with_graphics_backend(config.rhi_backend);
    desc.with_graphics_validation(config.graphics_debug, config.graphics_validation);
    if (!packed_app_archive.empty() || !packed_sys_archive.empty()) {
        desc.with_filesystem_backend(FSLoader::PHYSFS);
    }
    if (!packed_sys_archive.empty()) {
        desc.with_mount("sys://", packed_sys_archive, 0);
    } else {
        desc.with_mount("sys://", engine_caches_root, 1);
        desc.with_mount("sys://", engine_assets_root, 0);
    }
    if (!packed_app_archive.empty()) {
        desc.with_mount("app://", packed_app_archive, 0);
    } else {
        desc.with_mount("app://", caches_root, 1);
        desc.with_mount("app://", assets_root, 0);
    }
}

Own<Application> Project::create_application() const
{
    AppDescriptor desc;
    configure_app(desc);
    return std::make_unique<Application>(desc);
}

void Project::load_plugins()
{
    auto load_one = [this](const Path& p) {
        const auto            token = ScriptRegistry::next_token();
        ScriptRegistry::Scope scope(token);
#if defined(_WIN32)
        LYRA_PLUGIN handle = LoadLibraryA(p.string().c_str());
#else
        LYRA_PLUGIN handle = dlopen(p.string().c_str(), RTLD_NOW | RTLD_GLOBAL);
#endif
        if (handle) {
            spdlog::info("[Project] Loaded project plugin: {}", p.string());
            plugin_handles.push_back({handle, token});
        } else {
            ScriptRegistry::unregister(token);
            spdlog::warn("[Project] Failed to load project plugin '{}': {}", p.string(), Plugin<ScriptAPI>::get_error());
        }
    };

    // If Project.toml explicitly declares plugin paths, load only those
    if (manifest_loaded && !manifest.plugins.empty()) {
        for (const auto& entry : manifest.plugins) {
            Path p = entry.is_absolute() ? entry : (config.root / entry);
            if (!fs::exists(p)) {
                spdlog::warn("[Project] Declared plugin does not exist: {}", p.string());
                continue;
            }
            load_one(p);
        }
        return;
    }

    auto         exe_dir     = get_executable_path(config.argv0).parent_path();
    Vector<Path> search_dirs = {
        config.root / "Build",
        config.root / "Binaries",
        exe_dir / "lib",
        config.root / "lib",
    };
#if defined(__APPLE__)
    if (exe_dir.filename() == "MacOS") {
        search_dirs.push_back(exe_dir.parent_path() / "Frameworks");
    }
#endif

#if defined(_WIN32)
    const char* ext = ".dll";
#elif defined(__APPLE__)
    const char* ext = ".dylib";
#else
    const char* ext = ".so";
#endif

    HashSet<String> loaded_paths;
    for (const auto& dir : search_dirs) {
        if (!fs::exists(dir) || !fs::is_directory(dir)) continue;
        std::error_code ec;
        for (const auto& entry : fs::recursive_directory_iterator(dir, ec)) {
            if (ec || !entry.is_regular_file()) continue;
            auto p    = entry.path();
            auto name = p.filename().string();
            if (p.extension() != ext) continue;
            // Skip engine/runtime libraries if any were copied next to the plugin
            if (name.rfind("lyra-", 0) == 0 || name.rfind("libslang", 0) == 0 || name.rfind("libgfx", 0) == 0) continue;
            // Skip CMake scratch directories
            if (p.string().find("CMakeFiles") != String::npos) continue;

            auto canon = fs::weakly_canonical(p, ec).string();
            if (!loaded_paths.insert(canon).second) continue;

            load_one(p);
        }
    }
}

void Project::unload_plugins()
{
    for (auto it = plugin_handles.rbegin(); it != plugin_handles.rend(); ++it) {
        ScriptRegistry::unregister(it->script_token);
        if (it->handle) {
#if defined(_WIN32)
            FreeLibrary(it->handle);
#else
            dlclose(it->handle);
#endif
        }
    }
    plugin_handles.clear();
}

void Project::bind_layers(Application& app)
{
    app.get_services().add<Project*>(this);

    // asset layer
    {
        auto desc                      = AMSDescriptor{};
        desc.sys.assets_path           = engine_assets_root.c_str();
        desc.sys.caches_path           = engine_caches_root.c_str();
        desc.app.assets_path           = assets_root.c_str();
        desc.app.caches_path           = caches_root.c_str();
        desc.loader                    = app.get_file_loader();
        static const Path vfs_registry = "app://Assets.toml";
        desc.registry                  = !packed_app_archive.empty() ? vfs_registry.c_str() : registry_path.c_str();
        desc.watch                     = config.watch_assets;

        asset_layer = std::make_unique<AssetLayer>(desc);
        app.bind(*asset_layer);

        if (auto ams = app.get_services().try_get<AssetServer*>()) {
            register_default_assets(*ams);
        }
    }

    // timing layer
    timing_layer = std::make_unique<TimingLayer>();
    app.bind(*timing_layer);

    // input layer
    input_layer = std::make_unique<InputLayer>();
    app.bind(*input_layer);

    // When running from a packed release bundle (packs/sys.zip), register built-in
    // shading models from VFS before RenderLayer / renderers initialize.
    if (!packed_sys_archive.empty()) {
        if (auto loader = app.get_file_loader()) {
            static constexpr const char* k_builtin_models[] = {
                "sys://Shading/Clearcoat.matshader",
                "sys://Shading/Standard.matshader",
                "sys://Shading/Subsurface.matshader",
                "sys://Shading/Toon.matshader",
                "sys://Shading/Unlit.matshader",
            };
            MaterialValidationOptions opts{};
            for (const char* vpath : k_builtin_models) {
                if (!loader->exists(vpath)) continue;
                auto bytes = loader->read<char>(vpath);
                if (!bytes) continue;
                StringView          src(bytes->data(), bytes->size());
                MaterialShaderAsset parsed{};
                auto                res = MaterialShaderAsset::validate_source(src, vpath, opts, &parsed);
                if (!res.ok()) {
                    spdlog::warn("[Project] Failed to validate shading model '{}'", vpath);
                    continue;
                }
                auto id = ShadingModelRegistry::id_from_shader_id(parsed.shader_id);
                ShadingModelRegistry::register_matshader(id, parsed);
            }
            spdlog::info("[Project] Registered {} shading model(s) from packed sys://", ShadingModelRegistry::all_models().size());
        }
    }

    // render layer (owns GPU deletion queue + camera ECS systems)
    render_layer = std::make_unique<RenderLayer>();
    app.bind(*render_layer);

    // scene layer
    scene_layer = std::make_unique<SceneLayer>();
    app.bind(*scene_layer);

    // script layer
    script_layer = std::make_unique<ScriptLayer>();
    script_layer->set_simulation_state(config.simulation_state);
    app.bind(*script_layer);
}
