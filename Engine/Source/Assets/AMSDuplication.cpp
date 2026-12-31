#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include <absl/strings/ascii.h>
#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/FileSystem/VFSPath.h>
#include <Lyra/Assets/AMSDuplication.h>
#include <Lyra/Assets/Format/SceneAsset.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>
#include <Lyra/Assets/Format/PipelineAsset.h>
#include <Lyra/Assets/Format/ShaderAsset.h>

using namespace lyra;

static Path get_sidecar_path(Path path)
{
    path += ".import";
    return path;
}

static Optional<JSON> read_json_object(const Path& path)
{
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return std::nullopt;
    }
    std::ifstream sf(path);
    if (!sf.good() || sf.peek() == std::ifstream::traits_type::eof()) {
        return std::nullopt;
    }
    try {
        JSON j = JSON::parse(sf);
        if (j.is_object()) {
            return j;
        }
        return std::nullopt;
    } catch (...) {
        return std::nullopt;
    }
}

static bool write_json_file(const Path& path, const JSON& data, int indent = 2)
{
    std::ofstream f(path, std::ios::out | std::ios::trunc);
    if (!f.good()) {
        return false;
    }
    f << data.dump(indent);
    f.close();
    return !f.fail();
}

static OSPath caches_path_for_scheme(const AMSDescriptor& desc, StringView scheme)
{
    if (scheme == vfs::SchemeSys) return desc.sys.caches_path;
    if (scheme == vfs::SchemeApp) return desc.app.caches_path;
    return nullptr;
}

static void strip_import_ext(Path& full_path, Path& rel_path)
{
    if (full_path.extension() == ".import") {
        full_path.replace_extension("");
        if (rel_path.extension() == ".import") {
            rel_path.replace_extension("");
        }
    }
}

static bool is_decimal_uint64(StringView s, AssetID& out_val)
{
    if (s.empty() || s.size() > 20) {
        return false;
    }
    for (char c : s) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    try {
        out_val = static_cast<AssetID>(std::stoull(String(s)));
        return true;
    } catch (...) {
        return false;
    }
}

static bool is_usda_reference_attribute(StringView ext, StringView attr_name)
{
    if (ext == ".scene") {
        return attr_name == "lyra:model" ||
               attr_name == "lyra:mesh" ||
               attr_name == "lyra:material";
    }
    if (ext == ".material" || ext == ".mat") {
        if (attr_name == "lyra:albedoMap" ||
            attr_name == "lyra:normalMap" ||
            attr_name == "lyra:metallicRoughnessMap" ||
            attr_name == "lyra:emissiveMap" ||
            attr_name == "lyra:occlusionMap") {
            return true;
        }
        return attr_name.starts_with("inputs:") && attr_name.size() > 7;
    }
    return false;
}

static bool rewrite_usda_reference_line(String& line, StringView ext, const HashMap<AssetID, AssetID>& guid_remap)
{
    // Skip leading whitespace and USDA comments
    usize i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
        ++i;
    }
    if (i >= line.size() || line[i] == '#') {
        return false;
    }

    // Typed reference attributes in Lyra USDA files are strictly:
    //   custom string <attr_name> = "<decimal_guid>"
    constexpr StringView k_prefix = "custom string ";
    StringView           trimmed(line.data() + i, line.size() - i);
    if (!trimmed.starts_with(k_prefix)) {
        return false;
    }

    usize attr_start = i + k_prefix.size();
    while (attr_start < line.size() && (line[attr_start] == ' ' || line[attr_start] == '\t')) {
        ++attr_start;
    }
    usize attr_end = attr_start;
    while (attr_end < line.size() && line[attr_end] != ' ' && line[attr_end] != '\t' && line[attr_end] != '=') {
        ++attr_end;
    }
    StringView attr_name(line.data() + attr_start, attr_end - attr_start);
    if (!is_usda_reference_attribute(ext, attr_name)) {
        return false;
    }

    usize eq_pos = line.find('=', attr_end);
    if (eq_pos == String::npos) {
        return false;
    }
    usize q1 = line.find('"', eq_pos + 1);
    if (q1 == String::npos) {
        return false;
    }
    // Only whitespace is allowed between '=' and opening '"'
    for (usize k = eq_pos + 1; k < q1; ++k) {
        if (line[k] != ' ' && line[k] != '\t') {
            return false;
        }
    }
    usize q2 = line.find('"', q1 + 1);
    if (q2 == String::npos) {
        return false;
    }

    StringView val(line.data() + q1 + 1, q2 - (q1 + 1));
    AssetID    old_guid = 0;
    if (!is_decimal_uint64(val, old_guid) || old_guid == 0) {
        return false;
    }

    auto it = guid_remap.find(old_guid);
    if (it == guid_remap.end() || it->second == 0 || it->second == old_guid) {
        return false;
    }

    String new_str = std::to_string(it->second);
    line.replace(q1 + 1, q2 - (q1 + 1), new_str);
    return true;
}

static String remap_sub_asset_cache_path(StringView old_path, AssetID old_guid, AssetID new_guid)
{
    if (old_path.empty() || old_guid == 0 || new_guid == 0) {
        return String(old_path);
    }
    String path_str(old_path);
    String old_str = std::to_string(old_guid);
    String new_str = std::to_string(new_guid);
    usize  pos     = path_str.find(old_str);
    if (pos != String::npos) {
        path_str.replace(pos, old_str.size(), new_str);
    }
    return path_str;
}

AssetDuplicationTransaction::AssetDuplicationTransaction(AssetServer& server, DuplicationHooks in_hooks)
    : impl(*server.impl), hooks(std::move(in_hooks))
{
}

AssetDuplicationTransaction::AssetDuplicationTransaction(AssetServer::Impl& in_impl, DuplicationHooks in_hooks)
    : impl(in_impl), hooks(std::move(in_hooks))
{
}

bool AssetDuplicationTransaction::rewrite_typed_asset_references(
    const Path&                      file_path,
    const HashMap<AssetID, AssetID>& guid_remap)
{
    if (guid_remap.empty()) {
        return true;
    }

    String ext = absl::AsciiStrToLower(file_path.extension().string());
    if (ext != ".scene" && ext != ".material" && ext != ".mat") {
        return true;
    }

    std::ifstream in(file_path, std::ios::binary);
    if (!in.is_open()) {
        return false;
    }

    String output;
    String line;
    bool   modified = false;
    while (std::getline(in, line)) {
        bool has_cr = !line.empty() && line.back() == '\r';
        if (has_cr) {
            line.pop_back();
        }
        if (rewrite_usda_reference_line(line, ext, guid_remap)) {
            modified = true;
        }
        output += line;
        if (has_cr) {
            output.push_back('\r');
        }
        if (!in.eof()) {
            output.push_back('\n');
        }
    }
    in.close();

    if (!modified) {
        return true;
    }

    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out.write(output.data(), static_cast<std::streamsize>(output.size()));
    out.close();
    return !out.fail();
}

Result<void> AssetDuplicationTransaction::check_hook(DuplicationPhase phase, const Path& path)
{
    if (hooks.fail_at) {
        return hooks.fail_at(phase, path);
    }
    return {};
}

AssetTypeID AssetDuplicationTransaction::infer_type_id(const Path& file_path) const
{
    String ext = absl::AsciiStrToLower(file_path.extension().string());
    if (auto it = impl.loader_extensions.find(ext); it != impl.loader_extensions.end() && it->second) {
        return it->second->type_id;
    }
    if (auto it = impl.saver_extensions.find(ext); it != impl.saver_extensions.end() && it->second) {
        return it->second->type_id;
    }
    if (auto it = impl.cooker_extensions.find(ext); it != impl.cooker_extensions.end() && it->second) {
        return impl.find_asset_type_for_cooker(it->second);
    }
    if (ext == ".scene") return SceneAsset::type;
    if (ext == ".material" || ext == ".mat") return MaterialAsset::type;
    if (ext == ".matshader") return MaterialShaderAsset::type;
    if (ext == ".pipeline") return PipelineAsset::type;
    if (ext == ".shader" || ext == ".slang") return ShaderAsset::type;
    return {};
}

Result<void> AssetDuplicationTransaction::plan_file(
    const Path&       s_file,
    const Path&       d_file,
    const Path&       d_rel,
    HashSet<AssetID>& allocated)
{
    if (auto h = check_hook(DuplicationPhase::PLAN, s_file); !h) {
        return h;
    }

    PlannedFileCopy item{};
    item.src_file    = s_file;
    item.dst_file    = d_file;
    item.dst_rel     = d_rel;
    item.is_cookable = impl.has_cooker_for(d_file);

    Path src_import = get_sidecar_path(s_file);
    if (auto meta = read_json_object(src_import)) {
        item.has_import  = true;
        item.import_meta = std::move(*meta);
        if (item.import_meta.contains("guid") && item.import_meta["guid"].is_number_unsigned()) {
            item.old_guid = item.import_meta["guid"].get<AssetID>();
        }
        if (item.import_meta.contains("type") && item.import_meta["type"].is_string()) {
            item.type_id = parse_uuid(item.import_meta["type"].get<String>());
        }
    }

    if (item.old_guid == 0) {
        auto [_, s_rel_resolved] = impl.resolve_asset_path(s_file);
        if (!s_rel_resolved.empty()) {
            item.old_guid = with_shared_lock(impl.registry_mutex, [&] {
                return impl.registry.get_guid(s_rel_resolved.generic_string());
            });
        }
    }

    if (item.old_guid != 0 || item.has_import || item.is_cookable) {
        auto allocate_unique_guid = [&](AssetID seed_parent, StringView seed_name) -> AssetID {
            AssetID id = 0;
            if (seed_parent != 0 && !seed_name.empty()) {
                id           = deterministic_guid(seed_parent, seed_name);
                uint attempt = 0;
                while (id == 0 || allocated.contains(id) || !impl.registry.is_guid_available(id)) {
                    id = probe_guid(id, attempt++);
                }
            } else {
                do {
                    id = impl.registry.generate_guid();
                } while (id == 0 || allocated.contains(id) || !impl.registry.is_guid_available(id));
            }
            allocated.insert(id);
            return id;
        };

        with_lock(impl.registry_mutex, [&] {
            item.new_guid = allocate_unique_guid(0, {});
            if (item.old_guid != 0) {
                if (!item.type_id.valid()) {
                    item.type_id = impl.registry.get_type(item.old_guid);
                }
                item.old_dependencies = impl.registry.get_dependencies(item.old_guid);
            }

            // B1: Allocate fresh independent GUIDs and cache paths for owned generated sub-assets
            // (e.g., glTF/OBJ/STL meshes, materials, textures, skeletons, animations).
            if (item.import_meta.is_object() &&
                item.import_meta.contains("dependencies") &&
                item.import_meta["dependencies"].is_array()) {
                for (const auto& dep : item.import_meta["dependencies"]) {
                    if (!dep.is_object() ||
                        !dep.contains("name") || !dep["name"].is_string() ||
                        !dep.contains("guid") || !dep["guid"].is_number_unsigned()) {
                        continue;
                    }

                    AssetID old_sub_guid = dep["guid"].get<AssetID>();
                    String  dep_name     = dep["name"].get<String>();
                    String  dep_path     = (dep.contains("path") && dep["path"].is_string())
                                               ? dep["path"].get<String>()
                                               : String();

                    // Distinguish owned generated sub-assets from external source assets:
                    // owned sub-assets either live under "<parent>#<name>" in the registry,
                    // have a generated cache path without a source VFS scheme, or are absent as standalone source assets.
                    StringView existing_vpath = impl.registry.get_path(old_sub_guid);
                    bool       is_external    = !existing_vpath.empty() && existing_vpath.find('#') == StringView::npos;
                    if (is_external) {
                        continue;
                    }

                    AssetID new_sub_guid = allocate_unique_guid(item.new_guid, dep_name);
                    String  new_sub_path = remap_sub_asset_cache_path(dep_path, old_sub_guid, new_sub_guid);

                    PlannedSubAsset sub{};
                    sub.name     = dep_name;
                    sub.old_guid = old_sub_guid;
                    sub.new_guid = new_sub_guid;
                    sub.old_path = dep_path;
                    sub.new_path = new_sub_path;
                    item.sub_assets.push_back(std::move(sub));

                    if (old_sub_guid != 0) {
                        dup_plan.guid_remap[old_sub_guid] = new_sub_guid;
                    }
                }
            }
        });

        if (!item.type_id.valid()) {
            item.type_id = infer_type_id(d_file);
        }
        if (item.old_guid != 0) {
            dup_plan.guid_remap[item.old_guid] = item.new_guid;
        }
    }

    dup_plan.files.push_back(std::move(item));
    return {};
}

Result<void> AssetDuplicationTransaction::plan(const Path& source_path, const Path& destination_path)
{
    dup_plan = DuplicationPlan{};
    cache_stage.clear();
    promoted_files.clear();
    created_dirs.clear();
    staged = false;

    auto [src_full, src_rel] = impl.resolve_asset_path(source_path);
    if (src_full.empty() || src_rel.empty()) {
        return make_unexpected("AssetServer: Cannot duplicate asset with invalid source path: " + source_path.string());
    }

    std::error_code ec;
    if (!fs::exists(src_full, ec) || ec) {
        return make_unexpected("AssetServer: Cannot duplicate asset " + src_full.string() + ": source does not exist");
    }

    auto [dst_full, dst_rel] = impl.resolve_asset_path(destination_path);
    if (dst_full.empty() || dst_rel.empty()) {
        return make_unexpected("AssetServer: Cannot duplicate asset to invalid destination path: " + destination_path.string());
    }

    strip_import_ext(dst_full, dst_rel);
    if (fs::exists(dst_full, ec) || ec) {
        return make_unexpected("AssetServer: Cannot duplicate asset to " + dst_full.string() + ": destination already exists");
    }

    dup_plan.src_full = src_full;
    dup_plan.src_rel  = src_rel;
    dup_plan.dst_full = dst_full;
    dup_plan.dst_rel  = dst_rel;

    HashSet<AssetID> allocated;
    if (fs::is_directory(src_full, ec)) {
        if (ec) {
            return make_unexpected("AssetServer: Failed to inspect source directory " + src_full.string() + ": " + ec.message());
        }
        dup_plan.is_directory = true;

        Path canon_src = fs::weakly_canonical(src_full, ec);
        Path canon_dst = fs::weakly_canonical(dst_full, ec);
        if (!ec) {
            Path rel_check = fs::relative(canon_dst, canon_src, ec);
            if (!ec && !rel_check.empty() && *rel_check.begin() != "..") {
                return make_unexpected("AssetServer: Cannot duplicate directory into itself: " + dst_full.string());
            }
        }
        ec.clear();

        dup_plan.directories.push_back(dst_full);
        VFSPath dst_vp = VFSPath::parse(dst_rel.generic_string());

        fs::recursive_directory_iterator it(src_full, ec);
        fs::recursive_directory_iterator end;
        if (ec) {
            return make_unexpected("AssetServer: Failed to traverse directory " + src_full.string() + ": " + ec.message());
        }
        for (; it != end; it.increment(ec)) {
            if (ec) {
                return make_unexpected("AssetServer: Directory traversal error in " + src_full.string() + ": " + ec.message());
            }
            const auto& entry      = *it;
            Path        rel_to_src = fs::relative(entry.path(), src_full, ec);
            if (ec) {
                return make_unexpected("AssetServer: Failed to compute relative path for " + entry.path().string() + ": " + ec.message());
            }
            if (entry.is_directory(ec)) {
                if (ec) {
                    return make_unexpected("AssetServer: Failed to stat " + entry.path().string() + ": " + ec.message());
                }
                dup_plan.directories.push_back(dst_full / rel_to_src);
                continue;
            }
            if (!entry.is_regular_file(ec) || ec) {
                if (ec) {
                    return make_unexpected("AssetServer: Failed to stat " + entry.path().string() + ": " + ec.message());
                }
                continue;
            }
            if (entry.path().extension() == ".import") {
                continue;
            }
            Path   target_full = dst_full / rel_to_src;
            String sub         = dst_vp.path.empty() ? rel_to_src.generic_string() : (dst_vp.path + "/" + rel_to_src.generic_string());
            Path   target_rel(VFSPath(dst_vp.scheme, sub).to_string());
            if (auto res = plan_file(entry.path(), target_full, target_rel, allocated); !res) {
                return res;
            }
        }
    } else {
        if (ec) {
            return make_unexpected("AssetServer: Failed to stat " + src_full.string() + ": " + ec.message());
        }
        if (auto res = plan_file(src_full, dst_full, dst_rel, allocated); !res) {
            return res;
        }
    }

    return {};
}

JSON AssetDuplicationTransaction::build_copied_import_metadata(const PlannedFileCopy& item) const
{
    JSON meta    = item.import_meta.is_object() ? item.import_meta : JSON::object();
    meta["guid"] = item.new_guid;
    // Strip stale generated output fields while preserving user-configured import settings (M1).
    static constexpr const char* k_stale_output_keys[] = {
        "mtime",
        "time",
        "path",
        "thumbnail",
        "sh9",
        "shader_id",
        "shader_name",
        "shader_module",
        "shader_type",
        "params_size",
        "params",
    };
    for (const char* k : k_stale_output_keys) {
        meta.erase(k);
    }

    HashMap<String, const PlannedSubAsset*> sub_by_name;
    for (const auto& sub : item.sub_assets) {
        sub_by_name[sub.name] = &sub;
    }

    if (meta.contains("dependencies") && meta["dependencies"].is_array()) {
        JSON deps_json = JSON::array();
        for (const auto& d : meta["dependencies"]) {
            if (d.is_number_unsigned()) {
                AssetID orig_d = d.get<AssetID>();
                auto    map_it = dup_plan.guid_remap.find(orig_d);
                deps_json.push_back((map_it != dup_plan.guid_remap.end()) ? map_it->second : orig_d);
            } else if (d.is_object()) {
                JSON obj = d;
                if (obj.contains("name") && obj["name"].is_string()) {
                    auto sit = sub_by_name.find(obj["name"].get<String>());
                    if (sit != sub_by_name.end()) {
                        obj["guid"] = sit->second->new_guid;
                        if (!sit->second->new_path.empty()) {
                            obj["path"] = sit->second->new_path;
                        } else {
                            obj.erase("path");
                        }
                        deps_json.push_back(std::move(obj));
                        continue;
                    }
                }
                // External object reference: remap GUID only if it is part of the duplicated collection
                if (obj.contains("guid") && obj["guid"].is_number_unsigned()) {
                    AssetID orig_d = obj["guid"].get<AssetID>();
                    auto    map_it = dup_plan.guid_remap.find(orig_d);
                    if (map_it != dup_plan.guid_remap.end()) {
                        obj["guid"] = map_it->second;
                    }
                }
                deps_json.push_back(std::move(obj));
            } else {
                deps_json.push_back(d);
            }
        }
        meta["dependencies"] = std::move(deps_json);
    }

    return meta;
}

Vector<AssetID> AssetDuplicationTransaction::build_remapped_dependencies(const PlannedFileCopy& item) const
{
    Vector<AssetID> remapped;
    remapped.reserve(item.old_dependencies.size());
    for (AssetID dep : item.old_dependencies) {
        auto map_it = dup_plan.guid_remap.find(dep);
        remapped.push_back((map_it != dup_plan.guid_remap.end()) ? map_it->second : dep);
    }
    return remapped;
}

Result<void> AssetDuplicationTransaction::stage_files()
{
    std::error_code ec;

    for (const Path& dir : dup_plan.directories) {
        if (auto h = check_hook(DuplicationPhase::STAGE, dir); !h) {
            return h;
        }
        bool created = fs::create_directories(dir, ec);
        if (dir == dup_plan.dst_full) staged = created;
        if (ec || (dir == dup_plan.dst_full && !created)) {
            return make_unexpected("AssetServer: Failed to create directory " + dir.string() + ": " + ec.message());
        }
    }

    // Stage ALL files and rewrite typed references BEFORE scheduling any cooks (B2, B3).
    for (const auto& item : dup_plan.files) {
        if (auto h = check_hook(DuplicationPhase::STAGE, item.dst_file); !h) {
            return h;
        }
        if (item.dst_file.has_parent_path()) {
            fs::create_directories(item.dst_file.parent_path(), ec);
            if (ec) {
                return make_unexpected("AssetServer: Failed to create parent directory for " + item.dst_file.string() + ": " + ec.message());
            }
        }
        if (fs::exists(get_sidecar_path(item.dst_file), ec) || ec)
            return make_unexpected("Duplicate sidecar already exists at " + item.dst_file.string());
        bool copied = fs::copy_file(item.src_file, item.dst_file, fs::copy_options::none, ec);
        if (copied) staged = true;
        if (ec) {
            return make_unexpected("AssetServer: Failed to copy " + item.src_file.string() + " to " + item.dst_file.string() + ": " + ec.message());
        }

        if (auto h = check_hook(DuplicationPhase::REWRITE, item.dst_file); !h) {
            return h;
        }
        if (!rewrite_typed_asset_references(item.dst_file, dup_plan.guid_remap)) {
            return make_unexpected("AssetServer: Failed to rewrite typed references in " + item.dst_file.string());
        }

        // Pre-write .import sidecars for cookable items (fresh GUID, independent sub-asset IDs, preserved settings).
        if (item.is_cookable && item.new_guid != 0) {
            if (auto h = check_hook(DuplicationPhase::WRITE_METADATA, item.dst_file); !h) {
                return h;
            }
            JSON meta        = build_copied_import_metadata(item);
            Path import_path = get_sidecar_path(item.dst_file);
            if (!write_json_file(import_path, meta)) {
                return make_unexpected("AssetServer: Failed to write import metadata for " + item.dst_file.string());
            }
        }
    }

    return {};
}

Result<void> AssetDuplicationTransaction::cook_and_settle()
{
    Vector<std::pair<Path, Future<Result<AssetID>>>> pending_imports;
    String                                           first_error;

    for (const auto& item : dup_plan.files) {
        if (!item.is_cookable || item.new_guid == 0) {
            continue;
        }
        if (auto h = check_hook(DuplicationPhase::COOK, item.dst_file); !h) {
            if (first_error.empty()) {
                first_error = h.error();
            }
            break;
        }
        if (cache_stage.empty()) {
            auto vp   = VFSPath::parse(item.dst_rel.generic_string());
            auto root = caches_path_for_scheme(impl.descriptor, vp.scheme);
            if (!root || !*root) return make_unexpected("Missing duplication cache root");
            Path            stage = Path(root) / (".duplicate-" + std::to_string(item.new_guid));
            std::error_code ec;
            fs::create_directories(root, ec);
            if (ec || !fs::create_directory(stage, ec)) return make_unexpected("Cannot create private cache " + stage.string());
            cache_stage = stage;
        }
        pending_imports.emplace_back(item.dst_file, impl.import_asset(item.dst_rel, true, cache_stage));
    }

    // ALWAYS wait for EVERY scheduled cook job to settle before returning (prevents rollback races, B2).
    for (auto& [dst_file, fut] : pending_imports) {
        auto imp_res = fut.get();
        if (!imp_res && first_error.empty()) {
            first_error = "AssetServer: Failed to import duplicated asset " + dst_file.string() + ": " + imp_res.error();
        }
    }

    if (!first_error.empty()) {
        return make_unexpected(first_error);
    }
    return {};
}

Result<void> AssetDuplicationTransaction::promote_cache()
{
    if (cache_stage.empty()) return {};
    std::error_code ec;
    for (fs::recursive_directory_iterator it(cache_stage, ec), end; !ec && it != end; it.increment(ec)) {
        const auto& source = it->path();
        Path        dest   = cache_stage.parent_path() / source.lexically_relative(cache_stage);
        if (it->is_directory(ec)) {
            if (fs::create_directory(dest, ec)) created_dirs.push_back(dest);
        } else if (!ec) {
            // Never overwrite an unrelated cache file, even on a concurrent publish.
            fs::create_hard_link(source, dest, ec);
            if (ec && ec != std::errc::file_exists) fs::copy_file(source, dest, fs::copy_options::none, ec);
            if (!ec) promoted_files.push_back(dest);
        }
        if (ec) break;
    }
    if (!ec) fs::remove_all(cache_stage, ec);
    if (ec) return make_unexpected("Failed to publish duplicate caches: " + ec.message());
    cache_stage.clear();
    return {};
}

Result<void> AssetDuplicationTransaction::publish_and_verify()
{
    // Build only the new entries. No reader sees a partial batch or a failed cook.
    AssetRegistry batch;
    for (const auto& item : dup_plan.files) {
        if (!item.new_guid) continue;
        if (auto h = check_hook(DuplicationPhase::PUBLISH, item.dst_file); !h) return h;
        auto sidecar = get_sidecar_path(item.dst_file);
        if (item.is_cookable) {
            auto meta = read_json_object(sidecar);
            if (!meta || meta->value("guid", AssetID{}) != item.new_guid)
                return make_unexpected("Invalid duplicate metadata for " + item.dst_file.string());
            HashSet<AssetID> deps;
            impl.index_cooked_asset(batch, item.dst_rel, item.new_guid, item.type_id, *meta, deps);
        } else {
            if (item.has_import && !write_json_file(sidecar, build_copied_import_metadata(item)))
                return make_unexpected("Failed to write import metadata for " + item.dst_file.string());
            batch.update(item.new_guid, item.dst_rel.generic_string(), item.type_id, build_remapped_dependencies(item));
        }
    }
    for (const auto& item : dup_plan.files) {
        if (!item.new_guid) continue;
        if (auto h = check_hook(DuplicationPhase::VERIFY, item.dst_file); !h) return h;
        if (batch.get_guid(item.dst_rel.generic_string()) != item.new_guid)
            return make_unexpected("Invalid duplicate identity at " + item.dst_rel.generic_string());
        for (const auto& sub : item.sub_assets) {
            if (sub.new_guid == sub.old_guid || batch.get_path(sub.new_guid) != item.dst_rel.generic_string() + "#" + sub.name)
                return make_unexpected("Invalid duplicated sub-asset " + sub.name);
        }
    }
    if (auto result = promote_cache(); !result) return result;
    bool committed = with_lock(impl.registry_mutex, [&] {
        for (const auto& entry : batch.get_entries()) {
            if (!impl.registry.is_guid_available(entry.guid) || impl.registry.get_guid(batch.get_path(entry.guid))) return false;
        }
        for (const auto& entry : batch.get_entries()) {
            auto id = entry.guid;
            impl.registry.update(id, batch.get_path(id), batch.get_type(id), batch.get_dependencies(id), batch.get_cooked_path(id));
        }
        return true;
    });
    if (!committed) return make_unexpected("Duplicate identity already registered");
    staged = false;
    promoted_files.clear();
    created_dirs.clear();
    impl.revision.fetch_add(1, std::memory_order_release);
    impl.flush();
    for (const auto& item : dup_plan.files) {
        if (item.is_cookable && item.new_guid) impl.reload_asset(item.new_guid);
    }
    return {};
}

void AssetDuplicationTransaction::rollback()
{
    std::error_code ec;
    if (!cache_stage.empty()) fs::remove_all(cache_stage, ec);
    for (const auto& path : promoted_files)
        fs::remove(path, ec);
    for (auto it = created_dirs.rbegin(); it != created_dirs.rend(); ++it)
        fs::remove(*it, ec);

    // Remove staged filesystem artifacts.
    if (staged && !dup_plan.dst_full.empty()) {
        std::error_code rb_ec;
        if (fs::exists(dup_plan.dst_full, rb_ec)) {
            if (fs::is_directory(dup_plan.dst_full, rb_ec)) {
                fs::remove_all(dup_plan.dst_full, rb_ec);
            } else {
                fs::remove(dup_plan.dst_full, rb_ec);
                fs::remove(get_sidecar_path(dup_plan.dst_full), rb_ec);
            }
        }
    }
}

Result<void> AssetDuplicationTransaction::execute(const Path& source_path, const Path& destination_path)
{
    if (auto res = plan(source_path, destination_path); !res) {
        return res;
    }
    if (auto res = stage_files(); !res) {
        rollback();
        return res;
    }
    if (auto res = cook_and_settle(); !res) {
        rollback();
        return res;
    }
    if (auto res = publish_and_verify(); !res) {
        rollback();
        return res;
    }
    return {};
}
