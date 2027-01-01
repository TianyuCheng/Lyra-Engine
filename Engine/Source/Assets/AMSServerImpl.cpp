#include <ctime>
#include <fstream>
#include <iterator>

#include <absl/strings/ascii.h>
#include <Lyra/Utilities/Sync.h>
#include <Lyra/Assets/AMSServer.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Assets/AMSPreview.h>
#include <Lyra/Assets/AMSWatcher.h>
#include <Lyra/Assets/AMSRegistry.h>
#include <Lyra/FileSystem/VFSPath.h>
#include <Lyra/Utilities/Function.h>
#include <Lyra/JobSystem/JobSystem.h>
#include <Lyra/Assets/AMSServerImpl.h>
#include <Lyra/Assets/AMSDuplication.h>
#include <Lyra/Assets/Format/MeshAsset.h>
#include <Lyra/Assets/Format/ModelAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/SkeletonAsset.h>
#include <Lyra/Assets/Format/AnimationClipAsset.h>
#include <Lyra/Assets/Format/GaussianSplatAsset.h>

using namespace lyra;

static Path get_metadata_path(Path path)
{
    path += ".import";
    return path;
}

static time_t get_timestamp()
{
    time_t timestamp;
    time(&timestamp);
    return timestamp;
}

static Optional<JSON> load_json_file(const Path& path)
{
    std::error_code ec;
    if (!fs::exists(path, ec)) {
        return std::nullopt;
    }
    std::ifstream sf(path);
    if (!sf.good() || sf.peek() == std::ifstream::traits_type::eof()) {
        return std::nullopt;
    }
    try {
        return JSON::parse(sf);
    } catch (...) {
        return std::nullopt;
    }
}

static AssetID load_guid(const Path& path)
{
    auto json = load_json_file(path);
    if (json && json->contains("guid") && (*json)["guid"].is_number()) {
        return (*json)["guid"].get<AssetID>();
    }
    return 0;
}

static bool save_json(const Path& path, const JSON& data, int indent = 2)
{
    std::ofstream f(path, std::ios::out);
    if (!f.good()) {
        spdlog::error("Failed to open file for writing: {}", path.string());
        return false;
    }
    f << data.dump(indent);
    f.close();
    return !f.fail();
}

static time_t load_metadata_time(const Path& path)
{
    auto json = load_json_file(path);
    if (json && json->contains("time") && (*json)["time"].is_number()) {
        return (*json)["time"].get<time_t>();
    }
    return 0;
}

static time_t get_file_mtime(const Path& path)
{
    std::error_code ec;
    auto            ftime = fs::last_write_time(path, ec);
    if (ec) return 0;
#if defined(__cpp_lib_chrono) && __cpp_lib_chrono >= 201907L
    auto sctp = std::chrono::clock_cast<std::chrono::system_clock>(ftime);
    return std::chrono::system_clock::to_time_t(sctp);
#else
    auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
        ftime - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return std::chrono::system_clock::to_time_t(sctp);
#endif
}

static OSPath get_assets_path(const AMSDescriptor& desc, StringView scheme)
{
    if (scheme == vfs::SchemeSys) return desc.sys.assets_path;
    if (scheme == vfs::SchemeApp) return desc.app.assets_path;
    return nullptr;
}

static OSPath get_caches_path(const AMSDescriptor& desc, StringView scheme)
{
    if (scheme == vfs::SchemeSys) return desc.sys.caches_path;
    if (scheme == vfs::SchemeApp) return desc.app.caches_path;
    return nullptr;
}

static void strip_import_extension(Path& full_path, Path& rel_path)
{
    if (full_path.extension() == ".import") {
        full_path.replace_extension("");
        if (rel_path.extension() == ".import") {
            rel_path.replace_extension("");
        }
    }
}

static bool has_missing_cooked_paths(const AssetRegistry& registry)
{
    for (const auto& entry : registry.get_entries()) {
        if (entry.cooked_path != 0xFFFFFFFF) continue;
        StringView p = registry.get_path(entry.guid);
        if (p.find('#') != StringView::npos ||
            p.ends_with(".stl") || p.ends_with(".glb") || p.ends_with(".gltf") || p.ends_with(".obj")) {
            return true;
        }
    }
    return false;
}

static void initialize_registry(AssetRegistry& registry, const AMSDescriptor& desc)
{
    AssetRegistry::RebuildDesc rebuild_desc{
        .sys = desc.sys.assets_path,
        .app = desc.app.assets_path,
    };

    if (!desc.registry) {
        registry.rebuild(rebuild_desc);
        return;
    }

    // Load directly from VFS when given a virtual path (e.g. app://Assets.toml inside app.zip)
    String reg_str = Path(desc.registry).string();
    if (reg_str.find("://") != String::npos) {
        if (desc.loader && desc.loader->exists(reg_str.c_str())) {
            if (auto bytes = desc.loader->read<char>(reg_str.c_str())) {
                StringView text(bytes->data(), bytes->size());
                if (auto res = registry.load_toml_text(text); res) {
                    spdlog::info("Loaded AssetRegistry from VFS: {}", reg_str);
                    return;
                } else {
                    spdlog::error("Failed to parse VFS AssetRegistry '{}': {}", reg_str, res.error());
                    return;
                }
            }
        }
        spdlog::error("VFS AssetRegistry '{}' could not be read from FileLoader", reg_str);
        return;
    }

    if (auto res = registry.load(desc.registry); !res) {
        spdlog::info("AssetRegistry {} not found or failed to load. Rebuilding from source...", Path(desc.registry).string());
        registry.rebuild(rebuild_desc);
        (void)registry.save(desc.registry);
        return;
    }

    if (desc.sys.assets_path) {
        registry.scan(desc.sys.assets_path, vfs::SchemeSys);
    }

    if (desc.app.assets_path && has_missing_cooked_paths(registry)) {
        spdlog::info("AssetRegistry {} contains entries without cooked paths. Rebuilding from source...", Path(desc.registry).string());
        registry.rebuild(rebuild_desc);
        (void)registry.save(desc.registry);
    }
}

static void register_cooked_dependencies(
    const JSON&       metadata,
    const Path&       rel_path,
    StringView        scheme,
    AssetRegistry&    registry,
    Vector<AssetID>&  out_dep_guids,
    HashSet<AssetID>& out_current_guids)
{
    if (!metadata.contains("dependencies") || !metadata["dependencies"].is_array()) {
        return;
    }

    for (const auto& item : metadata["dependencies"]) {
        if (item.is_number()) {
            AssetID dep_guid = item.get<AssetID>();
            out_dep_guids.push_back(dep_guid);
            out_current_guids.insert(dep_guid);
            continue;
        }

        if (!item.is_object() || !item.contains("guid")) {
            continue;
        }

        AssetID dep_guid = item["guid"].get<AssetID>();
        out_dep_guids.push_back(dep_guid);
        out_current_guids.insert(dep_guid);

        if (!item.contains("name") || !item.contains("type")) {
            continue;
        }

        String      dep_name = item["name"].get<String>();
        AssetTypeID dep_type{};
        if (item["type"].is_string()) {
            dep_type = parse_uuid(item["type"].get<String>());
        } else if (item["type"].is_number()) {
            dep_type = AssetTypeID(item["type"].get<ulong>());
        }

        String dep_vpath = rel_path.generic_string() + "#" + dep_name;
        String dep_cooked_path;
        if (item.contains("path") && item["path"].is_string()) {
            String raw_dep  = item["path"].get<String>();
            dep_cooked_path = VFSPath::has_protocol(raw_dep) ? raw_dep : VFSPath(scheme, raw_dep).to_string();
        }

        registry.update(dep_guid, dep_vpath, dep_type, {}, dep_cooked_path);
    }
}

static void cleanup_orphaned_dependencies(
    const Optional<JSON>&   prev_meta,
    const HashSet<AssetID>& current_guids,
    OSPath                  caches_path,
    AssetRegistry&          registry,
    Vector<AssetID>&        out_orphaned_guids)
{
    if (!prev_meta || !prev_meta->contains("dependencies") || !(*prev_meta)["dependencies"].is_array()) {
        return;
    }

    std::error_code ec;
    for (const auto& item : (*prev_meta)["dependencies"]) {
        if (!item.is_object() || !item.contains("guid")) {
            continue;
        }
        AssetID prev_guid = item["guid"].get<AssetID>();
        if (current_guids.contains(prev_guid)) {
            continue;
        }

        if (caches_path && item.contains("path") && item["path"].is_string()) {
            Path old_cache = Path(caches_path) / item["path"].get<String>();
            fs::remove(old_cache, ec);
        }
        out_orphaned_guids.push_back(prev_guid);
        registry.remove(prev_guid);
    }
}

static void remove_metadata_cache_files(
    const JSON&      meta,
    OSPath           caches_path,
    AssetRegistry&   registry,
    Vector<AssetID>& out_removed_guids)
{
    if (!caches_path) return;

    std::error_code ec;
    if (meta.contains("thumbnail") && meta["thumbnail"].is_string()) {
        fs::remove(Path(caches_path) / meta["thumbnail"].get<String>(), ec);
    }
    if (meta.contains("path") && meta["path"].is_string()) {
        fs::remove(Path(caches_path) / meta["path"].get<String>(), ec);
    }
    if (!meta.contains("dependencies") || !meta["dependencies"].is_array()) {
        return;
    }

    for (const auto& dep : meta["dependencies"]) {
        if (!dep.is_object() || !dep.contains("guid")) continue;
        AssetID dep_guid = dep["guid"].get<AssetID>();
        if (dep.contains("path") && dep["path"].is_string()) {
            fs::remove(Path(caches_path) / dep["path"].get<String>(), ec);
        }
        out_removed_guids.push_back(dep_guid);
        registry.remove(dep_guid);
    }
}

static auto try_resolve_from_sidecar(
    const VFSPath& vp,
    AssetID        guid,
    OSPath         assets_path) -> Optional<String>
{
    if (!assets_path) return std::nullopt;

    auto   hash_pos  = vp.path.find('#');
    String container = (hash_pos != String::npos) ? vp.path.substr(0, hash_pos) : vp.path;
    Path   import_p  = Path(assets_path) / (container + ".import");

    auto meta = load_json_file(import_p);
    if (!meta) return std::nullopt;

    // check container asset cooked path
    if (hash_pos == String::npos && meta->contains("path") && (*meta)["path"].is_string()) {
        String cooked_path      = (*meta)["path"].get<String>();
        String canonical_cooked = VFSPath::has_protocol(cooked_path) ? cooked_path : VFSPath(vp.scheme, cooked_path).to_string();
        return canonical_cooked;
    }

    // check secondary dependencies
    if (!meta->contains("dependencies") || !(*meta)["dependencies"].is_array()) {
        return std::nullopt;
    }

    String dep_name = (hash_pos != String::npos) ? vp.path.substr(hash_pos + 1) : "";
    for (const auto& item : (*meta)["dependencies"]) {
        if (!item.is_object() || !item.contains("path") || !item["path"].is_string()) continue;
        bool match = (item.contains("guid") && item["guid"].is_number() && item["guid"].get<AssetID>() == guid) ||
                     (!dep_name.empty() && item.contains("name") && item["name"].get<String>() == dep_name);
        if (match) {
            String dep_cooked    = item["path"].get<String>();
            String canonical_dep = VFSPath::has_protocol(dep_cooked) ? dep_cooked : VFSPath(vp.scheme, dep_cooked).to_string();
            return canonical_dep;
        }
    }

    return std::nullopt;
}

static auto try_resolve_from_convention(
    const VFSPath& vp,
    AssetTypeID    type_id,
    AssetID        guid,
    OSPath         caches_path) -> Optional<String>
{
    if (!caches_path) return std::nullopt;

    static const HashMap<AssetTypeID, std::pair<CString, CString>> conventions = {
        {ModelAsset::type, {"models", ".model"}},
        {MaterialAsset::type, {"materials", ".material"}},
        {MeshAsset::type, {"meshes", ".mesh"}},
        {GaussianSplatAsset::type, {"gsplats", ".gsplat"}},
        {SkeletonAsset::type, {"skeletons", ".skel"}},
        {AnimationClipAsset::type, {"animations", ".anim"}},
    };

    auto it = conventions.find(type_id);
    if (it == conventions.end()) return std::nullopt;

    String candidate_rel = String(it->second.first) + "/" + std::to_string(guid) + it->second.second;
    if (fs::exists(Path(caches_path) / candidate_rel)) {
        String candidate = VFSPath(vp.scheme, candidate_rel).to_string();
        return candidate;
    }

    return std::nullopt;
}

void AssetServer::Impl::register_loader_api(AssetTypeID type_id, StringView type_name, AssetLoaderAPI loader, AssetConfigContext context)
{
    auto info       = std::make_unique<AssetProcessor>();
    info->type_name = String(type_name);
    info->type_id   = type_id;
    info->loader    = loader;
    info->assets    = {};

    context.server = owner;

    if (info->loader.configure) {
        info->loader.configure(context);
    }

    uint count = info->loader.get_supported_extensions(nullptr);

    Vector<CString> exts(count);
    info->loader.get_supported_extensions(exts.data());

    auto [it, success]       = processors.emplace(type_id, std::move(info));
    AssetProcessor* proc_ptr = it->second.get();

    for (uint i = 0; i < count; ++i) {
        loader_extensions.emplace(absl::AsciiStrToLower(exts[i]), proc_ptr);
    }
}

void AssetServer::Impl::register_cooker_api(AssetTypeID type_id, StringView type_name, AssetCookerAPI cooker, AssetConfigContext context)
{
    auto it = processors.find(type_id);
    if (it == processors.end()) {
        spdlog::error("AssetType ({}) has not been registered! Please register the loader first.", type_name);
        return;
    }

    auto& proc = it->second;

    context.server = owner;
    if (cooker.configure) {
        cooker.configure(context);
    }

    uint count = cooker.get_supported_extensions(nullptr);

    Vector<CString> exts(count);
    cooker.get_supported_extensions(exts.data());

    proc->cookers.push_back(cooker);
    AssetCookerAPI* cooker_ptr = &proc->cookers.back();

    for (uint i = 0; i < count; ++i) {
        cooker_extensions.emplace(absl::AsciiStrToLower(exts[i]), cooker_ptr);
    }
}

void AssetServer::Impl::register_saver_api(AssetTypeID type_id, StringView type_name, AssetSaverAPI saver, AssetConfigContext context)
{
    auto it = processors.find(type_id);
    if (it == processors.end()) {
        spdlog::error("AssetType ({}) has not been registered! Please register the loader first.", type_name);
        return;
    }

    auto& proc = it->second;

    context.server = owner;
    if (saver.configure) {
        saver.configure(context);
    }

    uint count = saver.get_supported_extensions(nullptr);

    Vector<CString> exts(count);
    saver.get_supported_extensions(exts.data());

    proc->saver = saver;

    for (uint i = 0; i < count; ++i) {
        saver_extensions.emplace(absl::AsciiStrToLower(exts[i]), proc.get());
    }
}

AssetServer::Impl::Impl(AssetServer* in_owner, const AMSDescriptor& in_descriptor)
    : owner(in_owner), descriptor(in_descriptor)
{
    assert(JobScheduler::is_initialized() && "JobScheduler must be initialized before creating AssetServer!");

    initialize_registry(registry, descriptor);

    if (descriptor.watch && descriptor.app.assets_path) {
        set_watching(true);
    }

    // configure preview generator
    PreviewDescriptor preview_desc{};
    if (descriptor.app.caches_path) {
        preview_desc.caches_root = descriptor.app.caches_path;
    } else if (descriptor.sys.caches_path) {
        preview_desc.caches_root = descriptor.sys.caches_path;
    }
    preview_desc.width    = 128;
    preview_desc.height   = 128;
    preview_desc.compiler = descriptor.compiler;

    if (preview_api().configure) {
        AssetConfigContext pctx{
            .server    = owner,
            .desc_data = &preview_desc,
            .desc_size = sizeof(PreviewDescriptor),
            .desc_type = PreviewDescriptor::type};
        preview_api().configure(pctx);
    }
}

void AssetServer::Impl::shutdown()
{
    if (shutting_down.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    // 1. Stop filesystem watcher producer so no new events can be enqueued.
    if (watcher) {
        watcher->stop();
    }

    // 2. Drop pending watcher events that have not yet been dispatched as imports.
    with_lock(pipeline_mutex, [&] {
        queued_fs_events.clear();
    });

    // 3. Drain accepted in-flight jobs while JobScheduler workers and FileLoader are still alive.
    if (JobScheduler::is_initialized()) {
        JobScheduler::wait_idle();
    }

    // 4. Drop any hot-reload versions completed while draining.
    {
        Vector<CompletedVersion> pending_versions;
        with_lock(pipeline_mutex, [&] {
            pending_versions = std::move(queued_completed_versions);
            queued_completed_versions.clear();
        });
    }
}

AssetServer::Impl::~Impl()
{
    shutdown();

    // unload all existing assets regardless of ref count
    for (auto& kv_processor : processors) {
        auto& processor = kv_processor.second;

        Vector<Ref<AssetVersion>> to_drop;
        with_lock(*processor->mutex, [&] {
            for (auto& kv : processor->assets) {
                auto record = kv.second;
                if (record->current) {
                    to_drop.push_back(std::move(record->current));
                }
                delete record;
            }
            processor->assets.clear();
        });
    }

    processors.clear();
}

void AssetServer::Impl::purge()
{
    Vector<Ref<AssetVersion>> to_destroy;

    for (auto& kv_processor : processors) {
        auto& processor = kv_processor.second;

        with_lock(*processor->mutex, [&] {
            for (auto it = processor->assets.begin(); it != processor->assets.end();) {
                auto record = it->second;
                // only purge if refcnt is 0 and it's not currently pending load
                if (record->refcnt == 0 && record->state != AssetLoadState::Pending) {
                    to_destroy.push_back(std::move(record->current));
                    delete record;
                    processor->assets.erase(it++);
                } else {
                    ++it;
                }
            }
        });
    }
    // to_destroy drops outside all locks; pinned Ref<const T> readers stay alive until released
}

void AssetServer::Impl::flush()
{
    if (preview_api().flush) {
        preview_api().flush();
    }
    with_lock(registry_mutex, [&] {
        (void)registry.flush(descriptor.registry);
    });
}

AssetID AssetServer::Impl::get_guid(FSPath path) const
{
    if (!path || path[0] == '\0') return 0;

    return with_shared_lock(registry_mutex, [&]() -> AssetID {
        AssetID guid = registry.get_guid(path);
        if (guid != 0) return guid;

        VFSPath vp = VFSPath::parse(path);
        if (vp.is_valid()) {
            return registry.get_guid(vp.to_string());
        }
        return 0;
    });
}

String AssetServer::Impl::get_path(AssetID guid) const
{
    return with_shared_lock(registry_mutex, [&]() -> String {
        return String(registry.get_path(guid));
    });
}

Vector<AssetRegistryInfo> AssetServer::Impl::list_assets(Optional<AssetTypeID> type_filter) const
{
    return with_shared_lock(registry_mutex, [&]() -> Vector<AssetRegistryInfo> {
        Vector<AssetRegistryInfo> out;
        for (const auto& entry : registry.get_entries()) {
            if (type_filter.has_value() && entry.type != *type_filter) {
                continue;
            }
            out.push_back(AssetRegistryInfo{
                .guid = entry.guid,
                .type = entry.type,
                .path = String(registry.get_path(entry.guid)),
            });
        }
        return out;
    });
}

void AssetServer::Impl::register_asset_entry(AssetID guid, const Path& path, AssetTypeID type_id, const Vector<AssetID>& dependencies, const Path& cooked_path)
{
    VFSPath vp = VFSPath::parse(path.generic_string());
    if (!vp.is_valid()) return;

    with_lock(registry_mutex, [&] {
        registry.update(guid, vp.to_string(), type_id, dependencies, cooked_path.generic_string());
    });
    revision.fetch_add(1, std::memory_order_release);
}

Ref<const void> AssetServer::Impl::get_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    auto it = processors.find(type_id);
    if (it == processors.end()) return nullptr;
    const auto& processor = it->second;

    Ref<AssetVersion> version = with_shared_lock(*processor->mutex, [&]() -> Ref<AssetVersion> {
        const auto it2 = processor->assets.find(handle.guid);
        if (it2 == processor->assets.end()) return nullptr;
        return it2->second->current;
    });
    if (!version || !version->data) return nullptr;
    return Ref<const void>(version, version->data);
}

Result<RawAssetHandle> AssetServer::Impl::load_asset(AssetTypeID type_id, FSPath path)
{
    if (!path || path[0] == '\0') return make_unexpected("Asset path is empty");
    AssetID guid = get_guid(path);
    if (guid == 0) return make_unexpected("Asset not registered in registry: " + String(path));

    return load_asset(type_id, guid);
}

Result<RawAssetHandle> AssetServer::Impl::load_asset(AssetTypeID type_id, AssetID guid)
{
    if (shutting_down.load(std::memory_order_acquire)) return make_unexpected("AssetServer is shutting down");
    if (guid == 0) return make_unexpected("Cannot load asset with null GUID");
    auto it = processors.find(type_id);
    if (it == processors.end()) return make_unexpected("No processor registered for asset type: " + to_string(type_id));
    AssetProcessor* processor_ptr = it->second.get();

    bool  should_load_deps = false;
    bool  should_schedule  = false;
    ulong load_generation  = 0;

    with_lock(*processor_ptr->mutex, [&] {
        auto it2 = processor_ptr->assets.find(guid);
        if (it2 == processor_ptr->assets.end()) {
            auto record                 = new AssetRecord();
            record->generation          = 1;
            record->refcnt              = 1;
            record->state               = AssetLoadState::Pending;
            load_generation             = record->generation;
            processor_ptr->assets[guid] = record;
            should_load_deps            = true;
            should_schedule             = true;
        } else {
            auto record = it2->second;
            if (record->refcnt == 0) should_load_deps = true;
            record->refcnt++;
            if (record->state == AssetLoadState::Failed) {
                record->generation++;
                record->state   = AssetLoadState::Pending;
                load_generation = record->generation;
                should_schedule = true;
            }
        }
    });

    if (should_load_deps) {
        load_dependencies(guid);
    }

    if (should_schedule) {
        String path = resolve_load_path(type_id, guid);
        JobScheduler::schedule(JobPriority::BACKGROUND, [this, processor_ptr, path, guid, load_generation]() {
            void*             loaded_data = processor_ptr->loader.load(descriptor.loader, path.c_str());
            Ref<AssetVersion> version;
            if (loaded_data) {
                version = make_ref<AssetVersion>(loaded_data, processor_ptr->loader.unload, load_generation);
            }
            bool assigned = with_lock(*processor_ptr->mutex, [&]() -> bool {
                auto it2 = processor_ptr->assets.find(guid);
                if (it2 == processor_ptr->assets.end()) {
                    return false;
                }
                if (it2->second->current != nullptr || it2->second->generation != load_generation) {
                    return false;
                }
                it2->second->state   = version ? AssetLoadState::Ready : AssetLoadState::Failed;
                it2->second->current = std::move(version);
                return true;
            });
            // If not assigned, version drops here outside the lock and calls unload
            (void)assigned;
        });
    }

    return RawAssetHandle{guid};
}

void AssetServer::Impl::load_dependencies(AssetID guid)
{
    Vector<std::pair<AssetTypeID, AssetID>> dep_loads;
    with_shared_lock(registry_mutex, [&] {
        auto deps = registry.get_dependencies(guid);
        dep_loads.reserve(deps.size());
        for (auto dep_guid : deps) {
            AssetTypeID dep_type = registry.get_type(dep_guid);
            if (dep_type != 0) {
                dep_loads.emplace_back(dep_type, dep_guid);
            }
        }
    });

    for (const auto& [dep_type, dep_guid] : dep_loads) {
        (void)load_asset(dep_type, dep_guid);
    }
}

void AssetServer::Impl::unload_dependencies(AssetID guid)
{
    Vector<std::pair<AssetTypeID, AssetID>> dep_unloads;
    with_shared_lock(registry_mutex, [&] {
        auto deps = registry.get_dependencies(guid);
        dep_unloads.reserve(deps.size());
        for (auto dep_guid : deps) {
            AssetTypeID dep_type = registry.get_type(dep_guid);
            if (dep_type != 0) {
                dep_unloads.emplace_back(dep_type, dep_guid);
            }
        }
    });

    for (const auto& [dep_type, dep_guid] : dep_unloads) {
        unload_asset(dep_type, RawAssetHandle{dep_guid});
    }
}

void AssetServer::Impl::unload_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    auto it = processors.find(type_id);
    if (it == processors.end()) return;
    auto& processor = it->second;

    bool should_unload_deps = false;

    with_lock(*processor->mutex, [&] {
        auto it2 = processor->assets.find(handle.guid);
        if (it2 != processor->assets.end()) {
            it2->second->refcnt--;
            if (it2->second->refcnt == 0) {
                should_unload_deps = true;
            }
        }
    });

    if (should_unload_deps) {
        unload_dependencies(handle.guid);
    }
}

void AssetServer::Impl::clone_asset(AssetTypeID type_id, RawAssetHandle handle)
{
    auto it = processors.find(type_id);
    if (it == processors.end()) return;
    auto& processor = it->second;

    with_lock(*processor->mutex, [&] {
        auto it2 = processor->assets.find(handle.guid);
        if (it2 != processor->assets.end()) {
            it2->second->refcnt++;
        }
    });
}

AssetTypeID AssetServer::Impl::find_asset_type_for_cooker(const AssetCookerAPI* cooker) const
{
    for (const auto& [tid, proc] : processors) {
        for (const auto& c : proc->cookers) {
            if (&c == cooker) {
                return tid;
            }
        }
    }
    return 0;
}

bool AssetServer::Impl::is_cook_up_to_date(const Path& source_path, const Path& import_path) const
{
    if (!fs::exists(import_path) || !fs::exists(source_path)) {
        return false;
    }
    time_t meta_time = load_metadata_time(import_path);
    time_t file_time = get_file_mtime(source_path);
    return meta_time > 0 && meta_time >= file_time;
}

AssetID AssetServer::Impl::resolve_or_create_guid(const Path& rel_path, const Path& import_path)
{
    AssetID guid = with_shared_lock(registry_mutex, [&] {
        return registry.get_guid(rel_path.generic_string());
    });
    if (guid == 0 && fs::exists(import_path)) {
        guid = load_guid(import_path);
    }
    if (guid == 0) {
        guid = with_lock(registry_mutex, [&] {
            return registry.generate_guid();
        });
    }
    return guid;
}

// Sidecars keep flat keys for existing cookers. Record output ownership so even
// plugin-specific generated fields are excluded from the next cook's inputs.
JSON AssetServer::Impl::import_inputs(const JSON& sidecar)
{
    JSON inputs = sidecar.is_object() ? sidecar : JSON::object();
    if (auto keys = sidecar.find("_generated"); keys != sidecar.end() && keys->is_array()) {
        for (const auto& key : *keys) {
            if (key.is_string() && key != "dependencies") inputs.erase(key.get<String>());
        }
    }
    // Legacy sidecars did not record output ownership.
    for (auto key : {"_generated", "time", "mtime", "path", "thumbnail", "sh9", "shader_id",
             "shader_name", "shader_module", "shader_type", "params_size", "params"}) {
        inputs.erase(key);
    }
    return inputs;
}

bool AssetServer::Impl::execute_cooker(AssetCookerAPI* cooker, const Path& source_path, OSPath caches_path, JSON& metadata)
{
    try {
        return cooker->process(metadata, (OSPath)source_path.c_str(), caches_path);
    } catch (const std::exception& e) {
        spdlog::error("Exception in cooker processing {}: {}", source_path.string(), e.what());
        return false;
    } catch (...) {
        spdlog::error("Unknown exception in cooker processing {}", source_path.string());
        return false;
    }
}

void AssetServer::Impl::index_cooked_asset(AssetRegistry& target, const Path& rel_path, AssetID guid, AssetTypeID type_id, const JSON& metadata, HashSet<AssetID>& current_dep_guids)
{
    Vector<AssetID> dependency_guids;
    auto            vp = VFSPath::parse(rel_path.generic_string());
    register_cooked_dependencies(metadata, rel_path, vp.scheme, target, dependency_guids, current_dep_guids);

    String cooked_path;
    if (metadata.contains("path") && metadata["path"].is_string()) {
        String raw_cooked = metadata["path"].get<String>();
        cooked_path       = VFSPath::has_protocol(raw_cooked) ? raw_cooked : VFSPath(vp.scheme, raw_cooked).to_string();
    }

    target.update(guid, rel_path.generic_string(), type_id, dependency_guids, cooked_path);
}

void AssetServer::Impl::commit_cooked_asset(const Path& import_path, const Path& rel_path, AssetID guid, AssetTypeID type_id, const JSON& metadata)
{
    auto prev_meta = load_json_file(import_path);
    save_json(import_path, metadata);

    HashSet<AssetID> current_dep_guids;
    Vector<AssetID>  orphaned_guids;

    with_lock(registry_mutex, [&] {
        VFSPath vp          = VFSPath::parse(rel_path.generic_string());
        OSPath  caches_path = get_caches_path(descriptor, vp.scheme);

        index_cooked_asset(registry, rel_path, guid, type_id, metadata, current_dep_guids);
        cleanup_orphaned_dependencies(prev_meta, current_dep_guids, caches_path, registry, orphaned_guids);
    });
    revision.fetch_add(1, std::memory_order_release);

    for (AssetID orphan_id : orphaned_guids) {
        unload_record(orphan_id);
    }

    reload_asset(guid);
}

AssetID AssetServer::Impl::cook_asset_task(AssetCookerAPI* cooker, const Path& source_path, const Path& import_path, const Path& rel_path, AssetID guid, const Path& cache_stage)
{
    with_lock(pipeline_mutex, [&] {
        current_cooking_asset = rel_path.string();
    });

    auto finish_task = [this, &rel_path](bool success) {
        with_lock(pipeline_mutex, [&] {
            if (current_cooking_asset == rel_path.string()) {
                current_cooking_asset.clear();
            }
        });
        if (success) {
            completed_cooks++;
        } else {
            failed_cooks++;
        }
        pending_cooks--;
        if (pending_cooks.load() == 0 && preview_api().flush) {
            preview_api().flush();
        }
    };

    try {
        AssetTypeID type_id = find_asset_type_for_cooker(cooker);
        if (type_id == 0) {
            spdlog::error("No processor registered for cooker cooking {}", rel_path.string());
            finish_task(false);
            return 0;
        }

        auto            previous = load_json_file(import_path);
        JSON            metadata = previous ? import_inputs(*previous) : JSON::object();
        HashSet<String> input_keys;
        for (auto it = metadata.begin(); it != metadata.end(); ++it)
            input_keys.insert(it.key());
        metadata["guid"]    = guid;
        metadata["version"] = "1";
        metadata["type"]    = to_string(type_id);
        metadata["time"]    = get_timestamp();

        VFSPath vp          = VFSPath::parse(rel_path.generic_string());
        OSPath  caches_path = get_caches_path(descriptor, vp.scheme);
        if (!cache_stage.empty()) caches_path = cache_stage.c_str();
        if (!execute_cooker(cooker, source_path, caches_path, metadata)) {
            spdlog::error("Failed to cook asset: {}", rel_path.string());
            finish_task(false);
            return 0;
        }

        JSON outputs = JSON::array();
        for (auto it = metadata.begin(); it != metadata.end(); ++it) {
            const auto& k = it.key();
            if (k != "guid" && k != "type" && k != "version" && k != "dependencies" && !input_keys.contains(k))
                outputs.push_back(k);
        }
        metadata["_generated"] = std::move(outputs);
        if (cache_stage.empty()) {
            commit_cooked_asset(import_path, rel_path, guid, type_id, metadata);
        } else if (!save_json(import_path, metadata)) {
            finish_task(false);
            return 0;
        }
        finish_task(true);
        return guid;
    } catch (const std::exception& e) {
        spdlog::error("Unexpected exception while importing {}: {}", rel_path.string(), e.what());
        finish_task(false);
        return 0;
    } catch (...) {
        spdlog::error("Unknown fatal error while importing {}", rel_path.string());
        finish_task(false);
        return 0;
    }
}

Future<Result<AssetID>> AssetServer::Impl::import_asset(const Path& path, bool force, Path cache_stage)
{
    if (shutting_down.load(std::memory_order_acquire)) {
        Promise<Result<AssetID>> p;
        p.set_value(make_unexpected("AssetServer is shutting down"));
        return p.get_future();
    }

    auto ext = absl::AsciiStrToLower(path.extension().string());
    auto it  = cooker_extensions.find(ext);
    if (it == cooker_extensions.end()) {
        spdlog::error("No cooker found for extension: {}", ext);
        Promise<Result<AssetID>> p;
        p.set_value(make_unexpected("No cooker found for extension: " + ext));
        return p.get_future();
    }

    auto [source_path, rel_path] = resolve_asset_path(path);
    if (source_path.empty() || rel_path.empty()) {
        spdlog::error("Cannot import asset with invalid path: {}", path.string());
        Promise<Result<AssetID>> p;
        p.set_value(make_unexpected("Cannot import asset with invalid path: " + path.string()));
        return p.get_future();
    }

    Path    import_path = get_metadata_path(source_path);
    AssetID guid        = resolve_or_create_guid(rel_path, import_path);

    if (!force && is_cook_up_to_date(source_path, import_path)) {
        Promise<Result<AssetID>> p;
        p.set_value(guid);
        return p.get_future();
    }

    pending_cooks++;

    auto promise = make_ref<Promise<Result<AssetID>>>();
    auto future  = promise->get_future();

    JobScheduler::schedule(JobPriority::BACKGROUND, [this, cooker = it->second, source_path, import_path, rel_path, guid, promise, cache_stage]() {
        try {
            AssetID result = cook_asset_task(cooker, source_path, import_path, rel_path, guid, cache_stage);
            if (result == 0) {
                promise->set_value(make_unexpected("Failed to cook asset: " + rel_path.string()));
            } else {
                promise->set_value(result);
            }
        } catch (...) {
            promise->set_value(make_unexpected("Exception occurred while cooking: " + rel_path.string()));
        }
    });

    return future;
}

std::pair<Path, Path> AssetServer::Impl::resolve_asset_path(const Path& path) const
{
    std::error_code ec;

    String path_str = path.generic_string();

    // 1. check if path is already a valid VFS path with scheme (e.g. "app://..." or "sys://...")
    if (VFSPath::has_protocol(path_str)) {
        VFSPath vp = VFSPath::parse(path_str);
        if (vp.is_valid()) {
            OSPath base = get_assets_path(descriptor, vp.scheme);
            if (base) {
                Path full_path = Path(base) / vp.path;
                Path rel_path  = Path(vp.to_string());
                strip_import_extension(full_path, rel_path);
                return {full_path, rel_path};
            }
        }
    }

    // 2. check if path is an absolute OS path
    Path norm = path.lexically_normal();
    if (norm.is_absolute()) {
        if (descriptor.app.assets_path) {
            Path base = Path(descriptor.app.assets_path).lexically_normal();
            Path rel  = fs::relative(norm, base, ec);
            if (!ec && !rel.empty() && *rel.begin() != "..") {
                Path   full_path = norm;
                String sub       = (rel == ".") ? "" : rel.generic_string();
                Path   rel_path  = Path(VFSPath(vfs::SchemeApp, sub).to_string());
                strip_import_extension(full_path, rel_path);
                return {full_path, rel_path};
            }
        }
        if (descriptor.sys.assets_path) {
            Path base = Path(descriptor.sys.assets_path).lexically_normal();
            Path rel  = fs::relative(norm, base, ec);
            if (!ec && !rel.empty() && *rel.begin() != "..") {
                Path   full_path = norm;
                String sub       = (rel == ".") ? "" : rel.generic_string();
                Path   rel_path  = Path(VFSPath(vfs::SchemeSys, sub).to_string());
                strip_import_extension(full_path, rel_path);
                return {full_path, rel_path};
            }
        }
    }

    // 3. bare relative path without scheme: default to app:// scheme
    if (descriptor.app.assets_path) {
        Path full_path = Path(descriptor.app.assets_path) / path;
        Path rel_path  = Path(VFSPath(vfs::SchemeApp, path.generic_string()).to_string());
        strip_import_extension(full_path, rel_path);
        return {full_path, rel_path};
    }

    return {};
}

void AssetServer::Impl::unload_record(AssetID guid)
{
    if (guid == 0) return;

    Vector<Ref<AssetVersion>> removed;
    for (auto& [type_id, processor] : processors) {
        with_lock(*processor->mutex, [&] {
            auto it = processor->assets.find(guid);
            if (it != processor->assets.end()) {
                auto record = it->second;
                if (record->current) {
                    removed.push_back(std::move(record->current));
                }
                delete record;
                processor->assets.erase(it);
            }
        });
    }
    // removed drops outside all locks; pinned Ref<const T> readers stay alive until released
}

void AssetServer::Impl::delete_metadata_and_caches(const Path& import_path, OSPath caches_path, AssetID guid)
{
    std::error_code ec;

    if (guid == 0 && fs::exists(import_path, ec)) {
        guid = load_guid(import_path);
    }

    if (guid != 0) {
        unload_record(guid);
        with_lock(registry_mutex, [&] {
            registry.remove(guid);
        });
    }

    auto meta = load_json_file(import_path);
    if (meta) {
        Vector<AssetID> removed_deps;
        with_lock(registry_mutex, [&] {
            remove_metadata_cache_files(*meta, caches_path, registry, removed_deps);
        });
        for (AssetID dep_id : removed_deps) {
            unload_record(dep_id);
        }

        fs::remove(import_path, ec);
    }
}

bool AssetServer::Impl::delete_directory_assets(const Path& dir_path, OSPath caches_path)
{
    std::error_code ec;

    Vector<Path> import_files;
    for (const auto& entry : fs::recursive_directory_iterator(dir_path, fs::directory_options::skip_permission_denied, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".import") {
            import_files.push_back(entry.path());
        }
    }

    for (const auto& import_file : import_files) {
        delete_metadata_and_caches(import_file, caches_path, 0);
    }

    fs::remove_all(dir_path, ec);

    Path dir_import = get_metadata_path(dir_path);
    if (fs::exists(dir_import, ec)) {
        fs::remove(dir_import, ec);
    }

    return !ec;
}

bool AssetServer::Impl::delete_single_asset(const Path& full_path, const Path& rel_path, OSPath caches_path)
{
    std::error_code ec;

    AssetID guid = 0;

    Path import_path = get_metadata_path(full_path);
    if (fs::exists(import_path, ec)) {
        guid = load_guid(import_path);
    }
    if (guid == 0) {
        guid = with_shared_lock(registry_mutex, [&] {
            return registry.get_guid(rel_path.generic_string());
        });
    }

    delete_metadata_and_caches(import_path, caches_path, guid);

    if (guid == 0) {
        with_lock(registry_mutex, [&] {
            registry.remove(rel_path.generic_string());
        });
    }

    if (fs::exists(full_path, ec)) {
        fs::remove(full_path, ec);
    }

    return true;
}

Result<void> AssetServer::Impl::delete_asset(const Path& path)
{
    auto [full_path, rel_path] = resolve_asset_path(path);
    if (full_path.empty() || rel_path.empty()) {
        spdlog::error("AssetServer: Cannot delete asset with invalid path: {}", path.string());
        return make_unexpected("AssetServer: Cannot delete asset with invalid path: " + path.string());
    }

    std::error_code ec;

    VFSPath vp          = VFSPath::parse(rel_path.generic_string());
    OSPath  caches_path = get_caches_path(descriptor, vp.scheme);

    bool success = false;
    if (fs::is_directory(full_path, ec)) {
        success = delete_directory_assets(full_path, caches_path);
    } else {
        success = delete_single_asset(full_path, rel_path, caches_path);
    }

    flush();
    revision.fetch_add(1, std::memory_order_release);
    if (!success) {
        return make_unexpected("Failed to delete asset: " + path.string());
    }
    return {};
}

Result<void> AssetServer::Impl::delete_asset(AssetID guid)
{
    String p = with_shared_lock(registry_mutex, [&] {
        return String(registry.get_path(guid));
    });
    if (!p.empty()) {
        return delete_asset(Path(p));
    }

    unload_record(guid);

    with_lock(registry_mutex, [&] {
        registry.remove(guid);
    });

    flush();
    return {};
}

std::pair<Path, Path> AssetServer::Impl::resolve_destination_path(const Path& src_full, const Path& destination) const
{
    auto [dst_full, dst_rel] = resolve_asset_path(destination);
    if (dst_full.empty() || dst_rel.empty()) {
        return {};
    }

    std::error_code ec;
    if (fs::is_directory(dst_full, ec)) {
        dst_full /= src_full.filename();
        VFSPath dst_vp = VFSPath::parse(dst_rel.generic_string());
        String  sub    = dst_vp.path.empty() ? src_full.filename().generic_string() : (dst_vp.path + "/" + src_full.filename().generic_string());
        dst_rel        = Path(VFSPath(dst_vp.scheme, sub).to_string());
    }

    strip_import_extension(dst_full, dst_rel);
    return {dst_full, dst_rel};
}

bool AssetServer::Impl::move_directory_assets(const Path& src_full, const Path& src_rel, const Path& dst_full, const Path& dst_rel)
{
    std::error_code ec;

    struct MovedEntry
    {
        AssetID guid;
        String  new_rel_path;
    };
    Vector<MovedEntry> moved_entries;

    VFSPath dst_vp = VFSPath::parse(dst_rel.generic_string());

    for (const auto& entry : fs::recursive_directory_iterator(src_full, fs::directory_options::skip_permission_denied, ec)) {
        if (!entry.is_regular_file(ec) || entry.path().extension() != ".import") continue;
        AssetID guid = load_guid(entry.path());
        if (guid == 0) continue;

        Path asset_path = entry.path();
        asset_path.replace_extension("");
        Path rel_to_src = fs::relative(asset_path, src_full, ec);
        if (ec) continue;

        String sub = dst_vp.path.empty() ? rel_to_src.generic_string() : (dst_vp.path + "/" + rel_to_src.generic_string());
        moved_entries.push_back({guid, VFSPath(dst_vp.scheme, sub).to_string()});
    }

    fs::rename(src_full, dst_full, ec);
    if (ec) {
        spdlog::error("AssetServer: Failed to move directory {} to {}: {}", src_full.string(), dst_full.string(), ec.message());
        return false;
    }

    Path src_dir_import = get_metadata_path(src_full);
    Path dst_dir_import = get_metadata_path(dst_full);
    if (fs::exists(src_dir_import, ec)) {
        fs::rename(src_dir_import, dst_dir_import, ec);
    }

    with_lock(registry_mutex, [&] {
        for (const auto& item : moved_entries) {
            registry.update(item.guid, item.new_rel_path, registry.get_type(item.guid), registry.get_dependencies(item.guid));
        }
    });

    return true;
}

bool AssetServer::Impl::move_single_asset(const Path& src_full, const Path& src_rel, const Path& dst_full, const Path& dst_rel)
{
    std::error_code ec;

    Path src_import = get_metadata_path(src_full);
    Path dst_import = get_metadata_path(dst_full);

    AssetID guid = 0;
    if (fs::exists(src_import, ec)) {
        guid = load_guid(src_import);
    }
    if (guid == 0) {
        guid = with_shared_lock(registry_mutex, [&] {
            return registry.get_guid(src_rel.generic_string());
        });
    }

    fs::rename(src_full, dst_full, ec);
    if (ec) {
        spdlog::error("AssetServer: Failed to move file {} to {}: {}", src_full.string(), dst_full.string(), ec.message());
        return false;
    }

    if (fs::exists(src_import, ec)) {
        fs::rename(src_import, dst_import, ec);
    }

    if (guid != 0) {
        with_lock(registry_mutex, [&] {
            registry.update(guid, dst_rel.generic_string(), registry.get_type(guid), registry.get_dependencies(guid));
        });
    }

    return true;
}

Result<void> AssetServer::Impl::move_asset(const Path& source_path, const Path& destination_path)
{
    auto [src_full, src_rel] = resolve_asset_path(source_path);
    if (src_full.empty() || src_rel.empty()) {
        spdlog::error("AssetServer: Cannot move asset with invalid source path: {}", source_path.string());
        return make_unexpected("AssetServer: Cannot move asset with invalid source path: " + source_path.string());
    }

    std::error_code ec;
    if (!fs::exists(src_full, ec)) {
        spdlog::error("AssetServer: Cannot move asset {}: source does not exist", src_full.string());
        return make_unexpected("AssetServer: Cannot move asset " + src_full.string() + ": source does not exist");
    }

    auto [dst_full, dst_rel] = resolve_destination_path(src_full, destination_path);
    if (dst_full.empty() || dst_rel.empty()) {
        spdlog::error("AssetServer: Cannot move asset to invalid destination path: {}", destination_path.string());
        return make_unexpected("AssetServer: Cannot move asset to invalid destination path: " + destination_path.string());
    }

    if (src_full == dst_full) {
        return {};
    }

    if (fs::exists(dst_full, ec)) {
        spdlog::error("AssetServer: Cannot move asset to {}: destination already exists", dst_full.string());
        return make_unexpected("AssetServer: Cannot move asset to " + dst_full.string() + ": destination already exists");
    }

    if (dst_full.has_parent_path()) {
        fs::create_directories(dst_full.parent_path(), ec);
    }

    bool success = false;
    if (fs::is_directory(src_full, ec)) {
        success = move_directory_assets(src_full, src_rel, dst_full, dst_rel);
    } else {
        success = move_single_asset(src_full, src_rel, dst_full, dst_rel);
    }

    if (success) {
        revision.fetch_add(1, std::memory_order_release);
        flush();
        return {};
    }
    return make_unexpected("Failed to move asset from " + src_full.string() + " to " + dst_full.string());
}

Result<void> AssetServer::Impl::duplicate_asset(const Path& source_path, const Path& destination_path)
{
    AssetDuplicationTransaction tx(*this);
    return tx.execute(source_path, destination_path);
}

Result<void> AssetServer::Impl::move_asset(AssetID guid, const Path& destination_path)
{
    String p = with_shared_lock(registry_mutex, [&] {
        return String(registry.get_path(guid));
    });
    if (p.empty()) {
        spdlog::error("AssetServer: Cannot move asset with GUID {:#x}: not found in registry", guid);
        return make_unexpected("AssetServer: Cannot move asset with GUID " + std::to_string(guid) + ": not found in registry");
    }
    return move_asset(Path(p), destination_path);
}

void AssetServer::Impl::reload_asset(AssetID guid)
{
    if (shutting_down.load(std::memory_order_acquire)) return;

    AssetTypeID type_id = with_shared_lock(registry_mutex, [&] {
        return registry.get_type(guid);
    });
    if (type_id == 0) return;

    auto it = processors.find(type_id);
    if (it == processors.end()) return;
    AssetProcessor* proc_ptr = it->second.get();

    ulong reload_generation = with_lock(*proc_ptr->mutex, [&]() -> ulong {
        auto it2 = proc_ptr->assets.find(guid);
        if (it2 != proc_ptr->assets.end() && it2->second->current != nullptr && it2->second->refcnt > 0) {
            return ++it2->second->generation;
        }
        return 0;
    });

    if (reload_generation == 0) return;

    String path = resolve_load_path(type_id, guid);
    JobScheduler::schedule(JobPriority::BACKGROUND, [this, proc_ptr, path, guid, type_id, reload_generation]() {
        try {
            void* new_data = proc_ptr->loader.load(descriptor.loader, path.c_str());
            if (new_data) {
                auto new_version = make_ref<AssetVersion>(new_data, proc_ptr->loader.unload, reload_generation);
                spdlog::info("AssetServer: Loaded hot-reload version {} for asset {} (GUID: {:#x})", reload_generation, path, guid);

                with_lock(pipeline_mutex, [&] {
                    queued_completed_versions.push_back(CompletedVersion{guid, type_id, reload_generation, std::move(new_version)});
                });
            }
        } catch (const std::exception& e) {
            spdlog::error("Failed to hot-reload asset {}: {}", path, e.what());
        } catch (...) {
            spdlog::error("Unknown error during hot-reload of asset {}", path);
        }
    });
}

String AssetServer::Impl::resolve_load_path(AssetTypeID type_id, AssetID guid)
{
    String raw_path;
    {
        SharedLock lock(registry_mutex);
        StringView cooked = registry.get_cooked_path(guid);
        if (!cooked.empty()) {
            return String(cooked);
        }

        StringView raw_path_sv = registry.get_path(guid);
        if (raw_path_sv.empty()) {
            return "";
        }
        raw_path = String(raw_path_sv);
    }

    VFSPath vp          = VFSPath::parse(raw_path);
    OSPath  assets_path = get_assets_path(descriptor, vp.scheme);
    OSPath  caches_path = get_caches_path(descriptor, vp.scheme);

    if (auto resolved = try_resolve_from_sidecar(vp, guid, assets_path)) {
        with_lock(registry_mutex, [&] {
            registry.update(guid, raw_path, type_id, registry.get_dependencies(guid), *resolved);
        });
        return *resolved;
    }

    if (auto resolved = try_resolve_from_convention(vp, type_id, guid, caches_path)) {
        with_lock(registry_mutex, [&] {
            registry.update(guid, raw_path, type_id, registry.get_dependencies(guid), *resolved);
        });
        return *resolved;
    }

    return raw_path;
}

void AssetServer::Impl::reimport_all(bool force)
{
    if (!descriptor.app.assets_path) return;
    Path assets_dir(descriptor.app.assets_path);
    if (!fs::exists(assets_dir)) return;

    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(assets_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        Path rel_to_app = fs::relative(entry.path(), assets_dir, ec);
        if (ec || rel_to_app.empty()) continue;
        if (has_cooker_for(entry.path())) {
            (void)import_asset(Path(VFSPath(vfs::SchemeApp, rel_to_app.generic_string()).to_string()), force);
        }
    }
}

void AssetServer::Impl::set_watching(bool enable)
{
    if (!descriptor.app.assets_path) return;

    if (enable) {
        if (shutting_down.load(std::memory_order_acquire)) return;
        if (!watcher) {
            watcher = std::make_unique<AssetWatcher>(Path(descriptor.app.assets_path));
            watcher->start([this](const Vector<AssetWatchEvent>& evts) {
                handle_watch_events(evts);
            });
            spdlog::info("AssetServer: Active asset directory watching started on: {}", Path(descriptor.app.assets_path).string());
        } else if (watcher->is_paused()) {
            watcher->resume();
            spdlog::info("AssetServer: Active asset directory watching resumed");
        }
    } else {
        if (watcher) {
            watcher->pause();
            spdlog::info("AssetServer: Active asset directory watching paused");
        }
    }
}

bool AssetServer::Impl::is_watching() const
{
    return watcher && watcher->is_running() && !watcher->is_paused();
}

AssetPipelineStats AssetServer::Impl::get_pipeline_stats() const
{
    AssetPipelineStats stats;
    stats.pending_count   = pending_cooks.load();
    stats.completed_count = completed_cooks.load();
    stats.failed_count    = failed_cooks.load();
    stats.watching        = is_watching();
    stats.current_asset   = with_lock(pipeline_mutex, [&] {
        return current_cooking_asset;
    });
    return stats;
}

bool AssetServer::Impl::has_cooker_for(const Path& path) const
{
    auto ext = absl::AsciiStrToLower(path.extension().string());
    return cooker_extensions.find(ext) != cooker_extensions.end();
}

void AssetServer::Impl::poll_events()
{
    if (shutting_down.load(std::memory_order_acquire)) return;

    Vector<CompletedVersion> completed;
    Deque<AssetWatchEvent>   fs_events;

    with_lock(pipeline_mutex, [&] {
        if (!queued_completed_versions.empty()) {
            completed = std::move(queued_completed_versions);
            queued_completed_versions.clear();
        }
        if (!queued_fs_events.empty()) {
            fs_events = std::move(queued_fs_events);
            queued_fs_events.clear();
        }
    });

    // 1. Process deferred filesystem watcher events on the main thread
    bool has_fs_changes = false;
    for (const auto& evt : fs_events) {
        if (evt.action == AssetWatchAction::Added || evt.action == AssetWatchAction::Modified) {
            if (has_cooker_for(evt.path)) {
                String vpath = VFSPath(vfs::SchemeApp, evt.path.generic_string()).to_string();
                spdlog::info("AssetServer: Watcher detected {} file {}, queuing cook...",
                    evt.action == AssetWatchAction::Added ? "added" : "modified",
                    vpath);
                (void)import_asset(Path(vpath), false);
            }
            has_fs_changes = true;
        } else if (evt.action == AssetWatchAction::Renamed) {
            handle_watch_rename(evt);
            has_fs_changes = true;
        } else if (evt.action == AssetWatchAction::Removed) {
            spdlog::info("AssetServer: Watcher detected file removed: {}", evt.path.string());
            has_fs_changes = true;
        }
    }

    // 2. Publish completed hot-reload versions at this single main-thread boundary
    Vector<std::pair<AssetID, AssetTypeID>> reloads;
    Vector<Ref<AssetVersion>>               displaced;

    for (auto& item : completed) {
        auto it = processors.find(item.type_id);
        if (it == processors.end()) continue;
        AssetProcessor* proc_ptr = it->second.get();

        Ref<AssetVersion> old_version;
        bool              published = with_lock(*proc_ptr->mutex, [&]() -> bool {
            auto it2 = proc_ptr->assets.find(item.guid);
            if (it2 == proc_ptr->assets.end()) {
                return false;
            }
            if (item.generation != it2->second->generation) {
                return false;
            }
            old_version          = std::move(it2->second->current);
            it2->second->current = std::move(item.version);
            return true;
        });

        if (published) {
            if (old_version) {
                displaced.push_back(std::move(old_version));
            }
            reloads.emplace_back(item.guid, item.type_id);
        }
        // If not published (deleted or stale generation), item.version drops here outside locks
    }

    // displaced drops outside all locks; pinned Ref<const T> readers stay alive until released
    displaced.clear();

    for (const auto& [guid, type_id] : reloads) {
        if (on_asset_reloaded) {
            on_asset_reloaded(guid, type_id);
        }
    }

    if (has_fs_changes && on_fs_changed) {
        on_fs_changed();
    }
}

Future<Path> AssetServer::Impl::preview(const PreviewScene& scene, JSON& metadata)
{
    return preview_api().generate_thumbnail(scene, metadata);
}

void AssetServer::Impl::set_on_asset_reloaded(AssetReloadCallback callback)
{
    with_lock(pipeline_mutex, [&] {
        on_asset_reloaded = std::move(callback);
    });
}

void AssetServer::Impl::set_on_filesystem_changed(FileSystemChangeCallback callback)
{
    with_lock(pipeline_mutex, [&] {
        on_fs_changed = std::move(callback);
    });
}

void AssetServer::Impl::handle_watch_rename(const AssetWatchEvent& evt)
{
    spdlog::info("AssetServer: Watcher detected rename from {} to {}",
        evt.old_path.string(), evt.path.string());

    if (evt.old_path.empty()) return;

    String old_vpath = VFSPath(vfs::SchemeApp, evt.old_path.generic_string()).to_string();
    String new_vpath = VFSPath(vfs::SchemeApp, evt.path.generic_string()).to_string();

    bool updated = with_lock(registry_mutex, [&]() -> bool {
        AssetID guid = registry.get_guid(old_vpath);
        if (guid == 0) return false;
        registry.update(guid, new_vpath, registry.get_type(guid), registry.get_dependencies(guid));
        return true;
    });
    if (!updated) return;
    revision.fetch_add(1, std::memory_order_release);

    // rename .import sidecar if it exists
    Path old_import = get_metadata_path(Path(descriptor.app.assets_path) / evt.old_path);
    Path new_import = get_metadata_path(Path(descriptor.app.assets_path) / evt.path);

    std::error_code ec;
    if (fs::exists(old_import)) {
        fs::rename(old_import, new_import, ec);
    }
}

void AssetServer::Impl::handle_watch_events(const Vector<AssetWatchEvent>& events)
{
    if (events.empty() || shutting_down.load(std::memory_order_acquire)) return;

    // Only enqueue on the watcher debounce thread; all mutations run on the main thread in poll_events().
    with_lock(pipeline_mutex, [&] {
        for (const auto& e : events) {
            queued_fs_events.push_back(e);
        }
    });
    revision.fetch_add(1, std::memory_order_release);
}

Result<void> AssetServer::Impl::save_asset(AssetTypeID type_id, const void* asset, OSPath path)
{
    if (!asset) {
        return make_unexpected("Cannot save null asset");
    }
    if (!path || path[0] == '\0') {
        return make_unexpected("Target save path is empty");
    }
    auto it = processors.find(type_id);
    if (it == processors.end() || !it->second->saver.has_value()) {
        spdlog::error("No saver registered for asset type ID: {}", to_string(type_id));
        return make_unexpected("No saver registered for asset type ID: " + to_string(type_id));
    }

    const auto& saver = it->second->saver.value();
    if (!saver.save) {
        spdlog::error("Saver for asset type ID {} has no save function defined", to_string(type_id));
        return make_unexpected("Saver for asset type ID " + to_string(type_id) + " has no save function defined");
    }

    if (!saver.save(asset, path)) {
        return make_unexpected("Failed to save asset to {}", to_string(path));
    }
    revision.fetch_add(1, std::memory_order_release);
    return {};
}
