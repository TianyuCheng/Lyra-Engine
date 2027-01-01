#include <fstream>

#include <Lyra/Assets.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/FileSystem.hpp>
#include <Lyra/Utilities/GUID.h>

#include "Panels/AssetBrowserView.h"
#include "Common/AssetDocumentManager.h"

using namespace lyra;

static String to_lower_str(StringView text)
{
    String out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

static bool read_all_text(const Path& path, String& out)
{
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) {
        return false;
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    out = ss.str();
    return true;
}

static bool write_all_text(const Path& path, StringView text)
{
    std::ofstream file(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    return !file.fail();
}

static StringView doc_kind_tag(InspectedAssetKind kind)
{
    return (kind == InspectedAssetKind::IMPORT_META) ? ":import" : ":doc";
}

String AssetDocumentManager::make_doc_key(
    InspectedAssetKind kind,
    AssetID            guid,
    bool               has_managed_guid,
    const Path&        file_path)
{
    StringView tag = doc_kind_tag(kind);
    if (has_managed_guid && guid != 0) {
        return "guid:" + std::to_string(guid) + String(tag);
    }
    if (file_path.empty()) {
        return {};
    }
    std::error_code ec;
    Path            canon = fs::weakly_canonical(file_path, ec);
    return (ec ? file_path.lexically_normal().generic_string() : canon.generic_string()) + String(tag);
}

void AssetDocumentManager::stash_active_if_needed()
{
    if (active_doc.kind == InspectedAssetKind::NONE || active_doc.file_path.empty()) {
        return;
    }
    String key = make_doc_key(active_doc.kind, active_doc.guid, active_doc.has_managed_guid, active_doc.file_path);
    if (key.empty()) {
        return;
    }
    if (active_doc.dirty || active_doc.import_dirty) {
        dirty_docs[key] = active_doc;
    } else {
        dirty_docs.erase(key);
    }
}

void AssetDocumentManager::sync_active_dirty_doc()
{
    stash_active_if_needed();
}

bool AssetDocumentManager::has_dirty() const
{
    if (active_doc.kind != InspectedAssetKind::NONE && (active_doc.dirty || active_doc.import_dirty)) {
        return true;
    }
    return !dirty_docs.empty();
}

usize AssetDocumentManager::dirty_count() const
{
    usize count = dirty_docs.size();
    if (active_doc.kind != InspectedAssetKind::NONE && (active_doc.dirty || active_doc.import_dirty)) {
        String key = make_doc_key(active_doc.kind, active_doc.guid, active_doc.has_managed_guid, active_doc.file_path);
        if (!key.empty() && !dirty_docs.contains(key)) {
            ++count;
        }
    }
    return count;
}

void AssetDocumentManager::resolve_current_paths(AppContext& context, AssetDocumentState& doc) const
{
    auto ams = context.services.try_get<AssetServer*>();
    if (!ams || !doc.has_managed_guid || doc.guid == 0) {
        return;
    }

    String latest_vpath = ams->get_path(doc.guid);
    if (latest_vpath.empty()) {
        return;
    }

    auto [resolved_full, _] = ams->resolve_asset_path(Path(latest_vpath));
    if (resolved_full.empty()) {
        return;
    }

    // Resolve current paths for BOTH source documents AND direct .import metadata documents (M2).
    if (doc.kind == InspectedAssetKind::IMPORT_META) {
        Path latest_sidecar = Path(resolved_full.string() + ".import");
        doc.import_path     = latest_sidecar;
        doc.file_path       = latest_sidecar;
        doc.vpath           = latest_vpath;
    } else {
        doc.file_path = resolved_full;
        doc.vpath     = latest_vpath;
        if (doc.has_import || !doc.import_path.empty()) {
            doc.import_path = Path(resolved_full.string() + ".import");
        }
    }
}

bool AssetDocumentManager::open(AppContext& context, const Path& file_path, StringView vpath)
{
    std::error_code ec;
    if (file_path.empty() || !fs::exists(file_path, ec) || !fs::is_regular_file(file_path, ec)) {
        return false;
    }

    // Preserve any unsaved edits on the currently active document before switching
    stash_active_if_needed();

    String             ext           = to_lower_str(file_path.extension().string());
    InspectedAssetKind resolved_kind = InspectedAssetKind::GENERIC;
    if (ext == ".mat" || ext == ".material") {
        resolved_kind = InspectedAssetKind::MATERIAL;
    } else if (ext == ".matshader") {
        resolved_kind = InspectedAssetKind::MATERIAL_SHADER;
    } else if (ext == ".pipeline") {
        resolved_kind = InspectedAssetKind::PIPELINE;
    } else if (ext == ".import") {
        resolved_kind = InspectedAssetKind::IMPORT_META;
    }

    String resolved_vpath(vpath);
    auto   browser = context.services.try_get<AssetBrowserView*>();
    if (resolved_vpath.empty() && browser) {
        Path lookup_path = (resolved_kind == InspectedAssetKind::IMPORT_META) ? Path(file_path).replace_extension("") : file_path;
        Path rel_app     = fs::relative(lookup_path, browser->get_app_root(), ec);
        if (!ec && !rel_app.empty() && *rel_app.begin() != "..") {
            resolved_vpath = VFSPath(vfs::SchemeApp, rel_app.generic_string()).to_string();
        } else if (!browser->get_sys_root().empty()) {
            ec.clear();
            Path rel_sys = fs::relative(lookup_path, browser->get_sys_root(), ec);
            if (!ec && !rel_sys.empty() && *rel_sys.begin() != "..") {
                resolved_vpath = VFSPath(vfs::SchemeSys, rel_sys.generic_string()).to_string();
            }
        }
    }

    AssetID resolved_guid = 0;
    auto    ams           = context.services.try_get<AssetServer*>();
    if (ams && !resolved_vpath.empty()) {
        String lookup_vp = resolved_vpath;
        if (lookup_vp.ends_with(".import")) {
            lookup_vp.resize(lookup_vp.size() - 7);
        }
        resolved_guid = ams->get_guid(lookup_vp.c_str());
    }
    if (resolved_guid == 0) {
        Path sidecar = (resolved_kind == InspectedAssetKind::IMPORT_META)
                           ? file_path
                           : Path(file_path.string() + ".import");
        if (fs::exists(sidecar, ec) && fs::is_regular_file(sidecar, ec)) {
            try {
                std::ifstream f(sidecar);
                if (f.is_open()) {
                    JSON meta = JSON::parse(f);
                    if (meta.is_object() && meta.contains("guid") && meta["guid"].is_number_unsigned()) {
                        resolved_guid = meta["guid"].get<AssetID>();
                    }
                }
            } catch (...) {
            }
        }
    }

    // Look up by kind-qualified GUID key first, then canonical path fallback (M2)
    String guid_key = make_doc_key(resolved_kind, resolved_guid, resolved_guid != 0, file_path);
    String path_key = make_doc_key(resolved_kind, 0, false, file_path);
    auto   it       = !guid_key.empty() ? dirty_docs.find(guid_key) : dirty_docs.end();
    if (it == dirty_docs.end() && !path_key.empty() && path_key != guid_key) {
        it = dirty_docs.find(path_key);
    }
    if (it != dirty_docs.end()) {
        active_doc           = it->second;
        active_doc.file_path = file_path;
        if (!resolved_vpath.empty()) {
            active_doc.vpath = resolved_vpath;
        }
        if (resolved_guid != 0) {
            active_doc.guid             = resolved_guid;
            active_doc.has_managed_guid = true;
        }
        if (active_doc.kind == InspectedAssetKind::IMPORT_META) {
            active_doc.import_path = file_path;
        } else if (active_doc.has_import) {
            Path new_sidecar = Path(file_path.string() + ".import");
            if (fs::exists(new_sidecar, ec)) {
                active_doc.import_path = new_sidecar;
            }
        }
        if (it->first != guid_key && !guid_key.empty()) {
            dirty_docs.erase(it);
            dirty_docs[guid_key] = active_doc;
        }
        if (active_doc.kind == InspectedAssetKind::MATERIAL && active_doc.guid != 0) {
            sync_material_to_render_world(context);
        }
        return true;
    }

    AssetDocumentState next{};
    next.kind             = resolved_kind;
    next.file_path        = file_path;
    next.vpath            = resolved_vpath;
    VFSPath parsed_vp     = VFSPath::parse(next.vpath);
    next.read_only        = parsed_vp.is_valid() && parsed_vp.scheme == vfs::SchemeSys;
    next.guid             = resolved_guid;
    next.has_managed_guid = (resolved_guid != 0);

    if (resolved_kind == InspectedAssetKind::MATERIAL) {
        bool loaded  = false;
        auto floader = context.services.try_get<FileLoader*>();
        if (floader && !next.vpath.empty()) {
            auto api = MaterialAsset::loader();
            if (api.load && api.unload) {
                if (void* raw = api.load(floader, next.vpath.c_str())) {
                    next.material = *static_cast<const MaterialAsset*>(raw);
                    api.unload(raw);
                    loaded = true;
                }
            }
        }
        if (!loaded && ams && !next.vpath.empty()) {
            if (auto res = ams->load_asset<MaterialAsset>(next.vpath.c_str()); res && res->valid()) {
                next.guid             = res->guid;
                next.has_managed_guid = true;
                if (auto pinned = ams->get_asset(*res)) {
                    next.material = *pinned;
                    loaded        = true;
                }
            }
        }
        if (next.guid == 0 && !next.vpath.empty()) {
            next.guid = deterministic_guid(0, next.vpath);
        }
        next.baseline_material = next.material;
        if (auto rw = context.services.try_get<RenderWorld*>(); rw && next.guid != 0) {
            rw->register_material(next.guid, next.material);
        }
    } else if (resolved_kind == InspectedAssetKind::MATERIAL_SHADER) {
        MaterialValidationOptions opts{};
        opts.fs_loader  = context.services.try_get<FileLoader*>();
        next.validation = MaterialShaderAsset::validate_file(file_path, opts, &next.matshader);
    } else if (resolved_kind == InspectedAssetKind::PIPELINE) {
        String text;
        if (read_all_text(file_path, text)) {
            next.pipeline = PipelineAsset::deserialize_toml(text);
        }
    } else if (resolved_kind == InspectedAssetKind::IMPORT_META) {
        next.import_path = file_path;
    }

    if (next.kind == InspectedAssetKind::IMPORT_META) {
        next.import_path = file_path;
    } else {
        Path sidecar = Path(file_path.string() + ".import");
        if (fs::exists(sidecar, ec) && fs::is_regular_file(sidecar, ec)) {
            next.import_path = sidecar;
        }
    }

    if (!next.import_path.empty()) {
        try {
            std::ifstream f(next.import_path);
            if (f.is_open()) {
                next.import_json     = JSON::parse(f);
                next.baseline_import = next.import_json;
                next.has_import      = next.import_json.is_object();
            }
        } catch (...) {
            next.has_import = false;
        }
    }

    active_doc = std::move(next);
    return true;
}

bool AssetDocumentManager::resume_dirty(AppContext& context)
{
    stash_active_if_needed();
    if (dirty_docs.empty()) return false;
    auto key = make_doc_key(active_doc.kind, active_doc.guid, active_doc.has_managed_guid, active_doc.file_path);
    auto it  = dirty_docs.find(key);
    if (it == dirty_docs.end() || ++it == dirty_docs.end()) it = dirty_docs.begin();
    active_doc = it->second;
    resolve_current_paths(context, active_doc);
    return true;
}

void AssetDocumentManager::clear_active()
{
    stash_active_if_needed();
    active_doc = {};
}

bool AssetDocumentManager::set_material_param(AppContext& context, StringView key, const MaterialParamValue& value)
{
    if (active_doc.kind != InspectedAssetKind::MATERIAL) {
        return false;
    }

    auto& mat = active_doc.material;
    mat.set(key, value);

    if (key == "base_color") {
        if (auto v = std::get_if<Vector4>(&value)) mat.base_color_factor = *v;
    } else if (key == "emissive") {
        if (auto v3 = std::get_if<Vector3>(&value)) {
            mat.emissive_factor = *v3;
        } else if (auto v4 = std::get_if<Vector4>(&value)) {
            mat.emissive_factor = Vector3(*v4);
        }
    } else if (key == "metallic") {
        if (auto v = std::get_if<float>(&value)) mat.metallic_factor = *v;
    } else if (key == "roughness") {
        if (auto v = std::get_if<float>(&value)) mat.roughness_factor = *v;
    } else if (key == "clear_coat") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_factor = *v;
    } else if (key == "clear_coat_roughness") {
        if (auto v = std::get_if<float>(&value)) mat.clear_coat_roughness = *v;
    } else if (key == "occlusion") {
        if (auto v = std::get_if<float>(&value)) mat.occlusion_strength = *v;
    } else if (key == "alpha_cutoff") {
        if (auto v = std::get_if<float>(&value)) mat.alpha_cutoff = *v;
    } else if (key == "normal_scale") {
        if (auto v = std::get_if<float>(&value)) mat.normal_scale = *v;
    }

    active_doc.dirty = true;
    sync_active_dirty_doc();

    if (auto rw = context.services.try_get<RenderWorld*>(); rw && active_doc.guid != 0) {
        if (!rw->set_material_param(active_doc.guid, key, value)) {
            rw->register_material(active_doc.guid, mat);
            (void)rw->set_material_param(active_doc.guid, key, value);
        }
    }
    return true;
}

bool AssetDocumentManager::set_material_texture(AppContext& context, StringView key, TextureAssetHandle texture)
{
    if (active_doc.kind != InspectedAssetKind::MATERIAL) {
        return false;
    }

    auto& mat = active_doc.material;
    mat.set_texture(key, texture);

    if (key == "albedo_map") {
        mat.albedo_map = texture;
    } else if (key == "normal_map") {
        mat.normal_map = texture;
    } else if (key == "metallic_roughness_map") {
        mat.metallic_roughness_map = texture;
    } else if (key == "emissive_map") {
        mat.emissive_map = texture;
    } else if (key == "occlusion_map") {
        mat.occlusion_map = texture;
    }

    active_doc.dirty = true;
    sync_active_dirty_doc();

    if (auto rw = context.services.try_get<RenderWorld*>(); rw && active_doc.guid != 0) {
        rw->register_material(active_doc.guid, mat);
        (void)rw->set_material_texture(active_doc.guid, key, texture);
    }
    return true;
}

bool AssetDocumentManager::set_import_metadata_field(StringView key, const JSON& value)
{
    if (!active_doc.has_import || active_doc.read_only) {
        return false;
    }
    active_doc.import_json[String(key)] = value;
    active_doc.import_dirty             = true;
    if (active_doc.kind == InspectedAssetKind::IMPORT_META) {
        active_doc.dirty = true;
    }
    sync_active_dirty_doc();
    return true;
}

void AssetDocumentManager::sync_material_to_render_world(AppContext& context)
{
    if (active_doc.kind != InspectedAssetKind::MATERIAL || active_doc.guid == 0) {
        return;
    }
    if (auto rw = context.services.try_get<RenderWorld*>()) {
        rw->register_material(active_doc.guid, active_doc.material);
    }
}

bool AssetDocumentManager::save_import_metadata(AppContext& context, bool trigger_reimport)
{
    if (!active_doc.has_import || active_doc.read_only) {
        return false;
    }

    // Always resolve current location from GUID before writing .import metadata (M2)
    resolve_current_paths(context, active_doc);
    if (active_doc.import_path.empty()) {
        return false;
    }

    // A source inspector and a standalone metadata tab can edit the same
    // sidecar. Merge disjoint edits and refuse to overwrite competing values.
    std::ifstream file(active_doc.import_path);
    auto          merged = JSON::parse(file, nullptr, false);
    if (!merged.is_object()) {
        active_doc.status_notice = "Cannot read the current .import metadata";
        sync_active_dirty_doc();
        return false;
    }
    file.close();
    const auto& base = active_doc.baseline_import;
    for (const auto& [key, value] : active_doc.import_json.items()) {
        if (base.contains(key) && base.at(key) == value) continue;
        if (merged.contains(key) && merged.at(key) == value) continue;
        if (merged.contains(key) != base.contains(key) || (base.contains(key) && merged.at(key) != base.at(key))) {
            active_doc.status_notice = "Conflicting .import edit to " + key + ". Reload to review.";
            sync_active_dirty_doc();
            return false;
        }
        merged[key] = value;
    }
    if (base.is_object()) {
        for (const auto& [key, base_value] : base.items()) {
            if (active_doc.import_json.contains(key)) continue;
            if (!merged.contains(key)) continue;
            if (merged.at(key) != base_value) {
                active_doc.status_notice = "Conflicting .import edit to " + key + ". Reload to review.";
                sync_active_dirty_doc();
                return false;
            }
            merged.erase(key);
        }
    }
    if (!write_all_text(active_doc.import_path, merged.dump(2))) {
        active_doc.status_notice = "Failed to save .import metadata";
        sync_active_dirty_doc();
        return false;
    }

    active_doc.import_json     = merged;
    active_doc.baseline_import = std::move(merged);
    active_doc.import_dirty    = false;
    if (active_doc.kind == InspectedAssetKind::IMPORT_META) {
        active_doc.dirty = false;
    }
    active_doc.status_notice = "Saved .import metadata";
    sync_active_dirty_doc();

    if (trigger_reimport) {
        if (auto ams = context.services.try_get<AssetServer*>()) {
            Path source_path = active_doc.import_path;
            source_path.replace_extension("");
            if (fs::exists(source_path) && ams->has_cooker_for(source_path)) {
                auto [full_path, rel_path] = ams->resolve_asset_path(source_path);
                if (!rel_path.empty()) {
                    (void)ams->import_asset(rel_path, true);
                    active_doc.status_notice = "Saved & queued re-import";
                }
            }
        }
    }
    return true;
}

bool AssetDocumentManager::save_active(AppContext& context)
{
    if (!is_open() || active_doc.read_only) return false;
    if (active_doc.kind == InspectedAssetKind::IMPORT_META || active_doc.kind == InspectedAssetKind::GENERIC)
        return active_doc.has_import && save_import_metadata(context, false);
    if ((active_doc.dirty || !active_doc.import_dirty) && !save_source(context)) return false;
    return !active_doc.import_dirty || save_import_metadata(context, false);
}

bool AssetDocumentManager::save_source(AppContext& context)
{
    if (!is_open() || active_doc.read_only || active_doc.file_path.empty()) {
        return false;
    }

    auto ams = context.services.try_get<AssetServer*>();
    resolve_current_paths(context, active_doc);

    String path_str(active_doc.file_path.string());

    switch (active_doc.kind) {
        case InspectedAssetKind::MATERIAL:
        {
            bool ok = false;
            if (ams) {
                auto res = ams->save_asset(active_doc.material, path_str.c_str());
                ok       = res.has_value();
            }
            if (!ok) {
                auto saver = MaterialAsset::saver();
                if (saver.save) {
                    ok = saver.save(&active_doc.material, path_str.c_str());
                }
            }
            if (!ok) {
                active_doc.status_notice = "Failed to save material";
                return false;
            }
            sync_material_to_render_world(context);
            if (ams && active_doc.guid != 0) {
                ams->reload_asset(active_doc.guid);
            }
            active_doc.baseline_material = active_doc.material;
            active_doc.dirty             = false;
            active_doc.status_notice     = "Material saved";
            sync_active_dirty_doc();
            return true;
        }
        case InspectedAssetKind::MATERIAL_SHADER:
        {
            bool ok = false;
            if (ams) {
                auto res = ams->save_asset(active_doc.matshader, path_str.c_str());
                ok       = res.has_value();
            }
            if (!ok) {
                auto saver = MaterialShaderAsset::saver();
                if (saver.save) {
                    ok = saver.save(&active_doc.matshader, path_str.c_str());
                }
            }
            if (!ok) {
                active_doc.status_notice = "Failed to save .matshader";
                return false;
            }
            MaterialValidationOptions opts{};
            opts.fs_loader           = context.services.try_get<FileLoader*>();
            active_doc.validation    = MaterialShaderAsset::validate_file(active_doc.file_path, opts);
            active_doc.dirty         = false;
            active_doc.status_notice = "Material shader saved";
            sync_active_dirty_doc();
            return true;
        }
        case InspectedAssetKind::PIPELINE:
        {
            String toml_text = active_doc.pipeline.serialize_toml();
            if (!write_all_text(active_doc.file_path, toml_text)) {
                active_doc.status_notice = "Failed to save .pipeline";
                return false;
            }
            active_doc.dirty         = false;
            active_doc.status_notice = "Pipeline saved";
            sync_active_dirty_doc();
            return true;
        }
        case InspectedAssetKind::IMPORT_META:
        case InspectedAssetKind::GENERIC:
        case InspectedAssetKind::NONE:
        default:
            return false;
    }
}

bool AssetDocumentManager::revert_active(AppContext& context)
{
    if (!is_open() || active_doc.file_path.empty()) {
        return false;
    }

    resolve_current_paths(context, active_doc);
    Path   path  = active_doc.file_path;
    String vpath = active_doc.vpath;
    String key   = make_doc_key(active_doc.kind, active_doc.guid, active_doc.has_managed_guid, path);
    if (!key.empty()) {
        dirty_docs.erase(key);
    }
    String path_key = make_doc_key(active_doc.kind, 0, false, path);
    if (!path_key.empty()) {
        dirty_docs.erase(path_key);
    }

    if (active_doc.kind == InspectedAssetKind::MATERIAL && active_doc.guid != 0) {
        if (auto rw = context.services.try_get<RenderWorld*>()) {
            rw->register_material(active_doc.guid, active_doc.baseline_material);
        }
    }
    active_doc.dirty        = false;
    active_doc.import_dirty = false;
    return open(context, path, vpath);
}

bool AssetDocumentManager::save_all_dirty(AppContext& context)
{
    stash_active_if_needed();
    if (dirty_docs.empty()) {
        return true;
    }

    AssetDocumentState           saved_active = active_doc;
    String                       active_key   = (saved_active.kind != InspectedAssetKind::NONE)
                                                    ? make_doc_key(saved_active.kind, saved_active.guid, saved_active.has_managed_guid, saved_active.file_path)
                                                    : String();
    Optional<AssetDocumentState> updated_active;
    Vector<String>               keys;
    keys.reserve(dirty_docs.size());
    for (const auto& [k, _] : dirty_docs) {
        keys.push_back(k);
    }

    bool all_ok = true;
    for (const auto& key : keys) {
        auto it = dirty_docs.find(key);
        if (it == dirty_docs.end()) {
            continue;
        }
        active_doc = it->second;
        bool ok    = save_active(context);
        if (!ok) all_ok = false;
        if (ok && key == active_key) {
            updated_active = active_doc;
        }
    }

    if (saved_active.kind != InspectedAssetKind::NONE) {
        if (auto it = dirty_docs.find(active_key); it != dirty_docs.end()) {
            active_doc = it->second;
        } else {
            active_doc = updated_active.has_value() ? std::move(*updated_active) : saved_active;
            resolve_current_paths(context, active_doc);
            if (active_doc.has_import) {
                std::ifstream file(active_doc.import_path);
                auto          current = JSON::parse(file, nullptr, false);
                if (current.is_object()) {
                    active_doc.import_json     = current;
                    active_doc.baseline_import = std::move(current);
                }
            }
            active_doc.dirty        = false;
            active_doc.import_dirty = false;
            if (active_doc.kind == InspectedAssetKind::MATERIAL) {
                active_doc.baseline_material = active_doc.material;
            }
        }
    } else {
        active_doc = {};
    }
    return all_ok;
}

void AssetDocumentManager::discard_all_dirty(AppContext& context)
{
    const bool active_was_dirty = active_doc.dirty || active_doc.import_dirty;
    stash_active_if_needed();
    if (auto rw = context.services.try_get<RenderWorld*>()) {
        for (const auto& [_, doc] : dirty_docs) {
            if (doc.kind == InspectedAssetKind::MATERIAL && doc.guid != 0) {
                rw->register_material(doc.guid, doc.baseline_material);
            }
        }
    }
    dirty_docs.clear();
    if (active_was_dirty && !revert_active(context)) active_doc = {};
    if (active_doc.kind == InspectedAssetKind::MATERIAL) {
        active_doc.material = active_doc.baseline_material;
    }
    active_doc.dirty        = false;
    active_doc.import_dirty = false;
}
