#include <fstream>

#include <Lyra/Assets/AMSRegistry.h>
#include <Lyra/FileSystem/VFSPath.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Config.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

using namespace lyra;

/**
 * binary file structure:
 * <char[4]> magic "LYRA"
 * <uint> version (current: 1)
 * <uint> entry count
 * <AssetEntry[]> array of entries:
 *   <AssetID> guid
 *   <AssetTypeID> type
 *   <uint> path_index
 *   <uint> cooked_path_index
 *   <uint> dependency_count
 *   <AssetID[]> dependencies
 * <uint> string table count
 * <uint:length> <string content> (repeated for each string)
 */

static constexpr uint REGISTRY_VERSION = 1;

static AssetTypeID parse_toml_type_id(const toml::node* node)
{
    if (!node) {
        return {};
    }
    if (auto str = node->as_string()) {
        return parse_uuid(str->get());
    }
    if (auto num = node->as_integer()) {
        return AssetTypeID(static_cast<ulong>(num->get()));
    }
    return {};
}

static Vector<AssetID> parse_toml_deps(const toml::node* node)
{
    Vector<AssetID> deps;
    auto            deps_arr = node ? node->as_array() : nullptr;
    if (!deps_arr) {
        return deps;
    }
    for (auto& dep : *deps_arr) {
        if (auto dep_int = dep.as_integer()) {
            deps.push_back(static_cast<AssetID>(dep_int->get()));
        }
    }
    return deps;
}
static constexpr CString REGISTRY_MAGIC = "LYRA";

static bool atomic_rename(const Path& tmp_path, const Path& target_path)
{
    std::error_code ec;
    fs::rename(tmp_path, target_path, ec);
    if (!ec) {
        return true;
    }
    fs::remove(tmp_path, ec);
    return false;
}

Result<void> AssetRegistry::load(const OSPath& path)
{
    if (!path) {
        spdlog::error("registry file is not specified!");
        return make_unexpected("Registry file path is not specified");
    }
    if (!fs::exists(path)) {
        return make_unexpected("Registry file does not exist: " + Path(path).string());
    }
    auto ext = Path(path).extension().string();
    if (ext == ".bin") {
        if (!load_binary(path)) {
            return make_unexpected("Failed to load binary registry: " + Path(path).string());
        }
        return {};
    }
    if (ext == ".toml") {
        if (!load_toml(path)) {
            return make_unexpected("Failed to load TOML registry: " + Path(path).string());
        }
        return {};
    }
    spdlog::error("Unsupported registry file: {}", Path(path).string());
    return make_unexpected("Unsupported registry file: " + Path(path).string());
}

Result<void> AssetRegistry::save(const OSPath& path)
{
    if (!path) {
        spdlog::error("registry file is not specified!");
        return make_unexpected("Registry file path is not specified");
    }
    auto ext = Path(path).extension().string();
    if (ext == ".bin") {
        if (!save_binary(path)) {
            return make_unexpected("Failed to save binary registry: " + Path(path).string());
        }
        return {};
    }
    if (ext == ".toml") {
        if (!save_toml(path)) {
            return make_unexpected("Failed to save TOML registry: " + Path(path).string());
        }
        return {};
    }
    spdlog::error("Unsupported registry file: {}", Path(path).string());
    return make_unexpected("Unsupported registry file: " + Path(path).string());
}

Result<void> AssetRegistry::flush(const OSPath& path)
{
    if (!dirty) {
        return {};
    }
    auto res = save(path);
    if (!res) {
        return res;
    }
    dirty = false;
    return {};
}

bool AssetRegistry::read_binary_entry(const char*& ptr, const char* end)
{
    if (ptr + sizeof(AssetID) + sizeof(AssetTypeID) + sizeof(uint) + sizeof(uint) > end) return false;

    AssetEntry entry;
    entry.guid = *reinterpret_cast<const AssetID*>(ptr);
    ptr += sizeof(AssetID);
    entry.type = *reinterpret_cast<const AssetTypeID*>(ptr);
    ptr += sizeof(AssetTypeID);
    entry.path = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);
    entry.cooked_path = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);

    if (ptr + sizeof(uint) > end) return false;
    uint dep_count = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);

    if (dep_count > 0) {
        if (ptr + dep_count * sizeof(AssetID) > end) return false;
        entry.dependencies.resize(dep_count);
        std::memcpy(entry.dependencies.data(), ptr, dep_count * sizeof(AssetID));
        ptr += dep_count * sizeof(AssetID);
    }

    entries.push_back(std::move(entry));
    return true;
}

bool AssetRegistry::load_binary(const OSPath& bin_path)
{
    std::ifstream f(bin_path, std::ios::binary | std::ios::ate);
    if (!f.good()) return false;

    usize size = static_cast<usize>(f.tellg());
    f.seekg(0, std::ios::beg);

    Vector<char> data(size);
    if (!f.read(data.data(), size)) return false;
    f.close();

    const char* ptr = data.data();
    const char* end = ptr + size;

    // magic
    if (ptr + 4 > end || std::memcmp(ptr, REGISTRY_MAGIC, 4) != 0) return false;
    ptr += 4;

    // version
    if (ptr + sizeof(uint) > end) return false;
    uint version = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);
    if (version != REGISTRY_VERSION) return false;

    // entries count
    if (ptr + sizeof(uint) > end) return false;
    uint entry_count = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);

    entries.clear();
    entries.reserve(entry_count);
    for (uint i = 0; i < entry_count; ++i) {
        if (!read_binary_entry(ptr, end)) return false;
    }

    // string table count
    if (ptr + sizeof(uint) > end) return false;
    uint string_count = *reinterpret_cast<const uint*>(ptr);
    ptr += sizeof(uint);

    string_table.clear();
    string_table.resize(string_count);
    for (uint i = 0; i < string_count; ++i) {
        if (ptr + sizeof(uint) > end) return false;
        uint length = *reinterpret_cast<const uint*>(ptr);
        ptr += sizeof(uint);

        if (static_cast<usize>(end - ptr) < length) return false;
        string_table[i].assign(ptr, length);
        ptr += length;
    }

    build_lookup_tables();
    dirty = false;
    return true;
}

bool AssetRegistry::save_binary(const OSPath& bin_path)
{
    Path target_path(bin_path);
    Path tmp_path = target_path;
    tmp_path += ".tmp";

    std::ofstream f(tmp_path, std::ios::binary | std::ios::trunc);
    if (!f.good()) return false;

    f.write(REGISTRY_MAGIC, 4);
    f.write(reinterpret_cast<const char*>(&REGISTRY_VERSION), sizeof(uint));

    uint entry_count = static_cast<uint>(entries.size());
    f.write(reinterpret_cast<const char*>(&entry_count), sizeof(uint));

    for (const auto& entry : entries) {
        f.write(reinterpret_cast<const char*>(&entry.guid), sizeof(AssetID));
        f.write(reinterpret_cast<const char*>(&entry.type), sizeof(AssetTypeID));
        f.write(reinterpret_cast<const char*>(&entry.path), sizeof(uint));
        f.write(reinterpret_cast<const char*>(&entry.cooked_path), sizeof(uint));

        uint dep_count = static_cast<uint>(entry.dependencies.size());
        f.write(reinterpret_cast<const char*>(&dep_count), sizeof(uint));
        if (dep_count > 0) {
            f.write(reinterpret_cast<const char*>(entry.dependencies.data()), dep_count * sizeof(AssetID));
        }
    }

    uint string_count = static_cast<uint>(string_table.size());
    f.write(reinterpret_cast<const char*>(&string_count), sizeof(uint));
    for (const auto& str : string_table) {
        uint length = static_cast<uint>(str.length());
        f.write(reinterpret_cast<const char*>(&length), sizeof(uint));
        f.write(str.data(), length);
    }

    f.flush();
    bool ok = f.good();
    f.close();
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp_path, ec);
        return false;
    }
    return atomic_rename(tmp_path, target_path);
}

void AssetRegistry::parse_toml_entry(const toml::array& e)
{
    if (e.size() < 3) return;

    auto guid_node = e.get(0) ? e.get(0)->as_integer() : nullptr;
    auto path_node = e.get(2) ? e.get(2)->as_string() : nullptr;
    if (!guid_node || !path_node) return;

    const AssetID     guid = static_cast<AssetID>(guid_node->get());
    const AssetTypeID type = parse_toml_type_id(e.get(1));
    String            path = path_node->get();
    Vector<AssetID>   deps;
    String            cooked_path;

    if (e.size() > 3) {
        if (auto cp = e.get(3)->as_string()) {
            cooked_path = cp->get();
        } else {
            deps = parse_toml_deps(e.get(3));
        }
    }

    if (e.size() > 4 && cooked_path.empty()) {
        if (auto cp = e.get(4)->as_string()) {
            cooked_path = cp->get();
        }
    }

    update(guid, path, type, deps, cooked_path);
}

Result<void> AssetRegistry::load_toml_text(StringView toml_text)
{
    try {
        auto config   = toml::parse(toml_text);
        auto ver_node = config["version"].as_integer();
        if (!ver_node || ver_node->get() < REGISTRY_VERSION) {
            return make_unexpected("AssetRegistry TOML is outdated or missing version");
        }

        entries.clear();
        string_table.clear();

        if (auto arr = config["entries"].as_array()) {
            for (auto& entry_node : *arr) {
                if (auto e = entry_node.as_array()) {
                    parse_toml_entry(*e);
                }
            }
        }

        build_lookup_tables();
        dirty = false;
        return {};
    } catch (const std::exception& e) {
        return make_unexpected(String("Failed to parse TOML registry: ") + e.what());
    }
}

bool AssetRegistry::load_toml(const OSPath& toml_path)
{
    try {
        auto config   = toml::parse_file(toml_path);
        auto ver_node = config["version"].as_integer();
        if (!ver_node || ver_node->get() < REGISTRY_VERSION) {
            spdlog::warn("AssetRegistry TOML at {} is outdated or missing version. Rebuild required.", Path(toml_path).string());
            return false;
        }

        entries.clear();
        string_table.clear();

        if (auto arr = config["entries"].as_array()) {
            for (auto& entry_node : *arr) {
                if (auto e = entry_node.as_array()) {
                    parse_toml_entry(*e);
                }
            }
        }

        build_lookup_tables();
        dirty = false;
        return true;
    } catch (const std::exception& e) {
        spdlog::error("Failed to load TOML registry: {}", e.what());
        return false;
    }
}

toml::array AssetRegistry::serialize_toml_entry(const AssetEntry& entry) const
{
    toml::array e;
    e.push_back(static_cast<int64_t>(entry.guid));
    e.push_back(to_string(entry.type));
    e.push_back(string_table[entry.path]);

    if (!entry.dependencies.empty()) {
        toml::array deps_arr;
        for (auto dep : entry.dependencies) {
            deps_arr.push_back(static_cast<int64_t>(dep));
        }
        e.push_back(std::move(deps_arr));
    } else {
        e.push_back(toml::array{});
    }

    if (entry.cooked_path != 0xFFFFFFFF && entry.cooked_path < string_table.size()) {
        e.push_back(string_table[entry.cooked_path]);
    }
    return e;
}

bool AssetRegistry::save_toml(const OSPath& toml_path)
{
    Path target_path(toml_path);
    Path tmp_path = target_path;
    tmp_path += ".tmp";

    std::ofstream f(tmp_path, std::ios::trunc);
    if (!f.good()) return false;

    toml::array entries_arr;
    for (const auto& entry : entries) {
        entries_arr.push_back(serialize_toml_entry(entry));
    }

    toml::table root;
    root.insert("version", static_cast<int64_t>(REGISTRY_VERSION));
    root.insert("entries", entries_arr);

    f << root;
    f.flush();
    bool ok = f.good();
    f.close();
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp_path, ec);
        return false;
    }
    return atomic_rename(tmp_path, target_path);
}

void AssetRegistry::parse_import_dependency(const JSON& item, StringView canonical_parent, StringView scheme, Vector<AssetID>& out_dependencies)
{
    if (item.is_number()) {
        out_dependencies.push_back(item.get<AssetID>());
        return;
    }

    if (!item.is_object() || !item.contains("guid")) {
        return;
    }

    AssetID dep_guid = item["guid"].get<AssetID>();
    out_dependencies.push_back(dep_guid);

    if (!item.contains("name") || !item.contains("type")) {
        return;
    }

    String      dep_name = item["name"].get<String>();
    AssetTypeID dep_type{};
    if (item["type"].is_string()) {
        dep_type = parse_uuid(item["type"].get<String>());
    } else if (item["type"].is_number()) {
        dep_type = AssetTypeID(item["type"].get<ulong>());
    }

    String dep_cooked_path;
    if (item.contains("path") && item["path"].is_string()) {
        String raw_dep  = item["path"].get<String>();
        dep_cooked_path = VFSPath::has_protocol(raw_dep) ? raw_dep : VFSPath(scheme, raw_dep).to_string();
    }

    update(dep_guid, String(canonical_parent) + "#" + dep_name, dep_type, {}, dep_cooked_path);
}

void AssetRegistry::scan_import_file(const Path& import_path, const OSPath& assets_dir, StringView scheme)
{
    std::ifstream f(import_path);
    if (!f.good()) return;

    try {
        JSON metadata = JSON::parse(f);
        if (!metadata.contains("guid")) return;

        AssetID     guid = metadata["guid"].get<AssetID>();
        AssetTypeID type{};
        if (metadata.contains("type")) {
            if (metadata["type"].is_string()) {
                type = parse_uuid(metadata["type"].get<String>());
            } else if (metadata["type"].is_number()) {
                type = AssetTypeID(metadata["type"].get<ulong>());
            }
        }

        // path relative to assets_dir, without .import
        String relative_path  = fs::relative(import_path, assets_dir).generic_string();
        relative_path         = relative_path.substr(0, relative_path.find_last_of('.'));
        String canonical_path = VFSPath(scheme, relative_path).to_string();

        String cooked_path;
        if (metadata.contains("path") && metadata["path"].is_string()) {
            String raw_cooked = metadata["path"].get<String>();
            cooked_path       = VFSPath::has_protocol(raw_cooked) ? raw_cooked : VFSPath(scheme, raw_cooked).to_string();
        }

        Vector<AssetID> dependencies;
        if (metadata.contains("dependencies") && metadata["dependencies"].is_array()) {
            for (const auto& item : metadata["dependencies"]) {
                parse_import_dependency(item, canonical_path, scheme, dependencies);
            }
        }

        update(guid, canonical_path, type, dependencies, cooked_path);
    } catch (const std::exception& e) {
        spdlog::error("Failed to parse metadata from {}: {}", import_path.string(), e.what());
    }
}

void AssetRegistry::scan(const OSPath& assets_dir, StringView scheme)
{
    if (!assets_dir || !fs::exists(assets_dir) || !fs::is_directory(assets_dir)) {
        return;
    }

    StringView scheme_str = scheme.empty() ? vfs::SchemeApp : scheme;

    for (const auto& entry : fs::recursive_directory_iterator(assets_dir)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".import") {
            continue;
        }
        scan_import_file(entry.path(), assets_dir, scheme_str);
    }
    dirty = true;
}

void AssetRegistry::rebuild(const RebuildDesc& desc)
{
    entries.clear();
    string_table.clear();
    guid_to_entry_index.clear();
    path_to_guid.clear();

    if (desc.sys) {
        scan(desc.sys, vfs::SchemeSys);
    }
    if (desc.app) {
        scan(desc.app, vfs::SchemeApp);
    }
}

uint AssetRegistry::intern_string(StringView str)
{
    if (str.empty()) return 0xFFFFFFFF;

    for (uint i = 0; i < string_table.size(); ++i) {
        if (string_table[i] == str) {
            return i;
        }
    }
    uint index = static_cast<uint>(string_table.size());
    string_table.push_back(String(str));
    return index;
}

void AssetRegistry::update(AssetID guid, StringView path, AssetTypeID type, const Vector<AssetID>& dependencies, StringView cooked_path)
{
    uint string_index = intern_string(path);
    uint cooked_index = intern_string(cooked_path);

    auto it = guid_to_entry_index.find(guid);
    if (it != guid_to_entry_index.end()) {
        uint  entry_index = it->second;
        auto& entry       = entries[entry_index];

        // Remove old source path mapping before updating the entry
        if (entry.path < string_table.size()) {
            auto pit = path_to_guid.find(string_table[entry.path]);
            if (pit != path_to_guid.end() && pit->second == guid) {
                path_to_guid.erase(pit);
            }
        }

        // Remove old cooked path mapping when cooked_path is being replaced
        if (cooked_index != 0xFFFFFFFF && entry.cooked_path != 0xFFFFFFFF && entry.cooked_path < string_table.size()) {
            auto cit = path_to_guid.find(string_table[entry.cooked_path]);
            if (cit != path_to_guid.end() && cit->second == guid) {
                path_to_guid.erase(cit);
            }
        }

        entry.path         = string_index;
        entry.type         = type;
        entry.dependencies = dependencies;
        if (cooked_index != 0xFFFFFFFF) {
            entry.cooked_path = cooked_index;
        }

        // Re-register preserved cooked path in case it matched the removed source path
        if (entry.cooked_path != 0xFFFFFFFF && entry.cooked_path < string_table.size()) {
            path_to_guid[string_table[entry.cooked_path]] = guid;
        }
    } else {
        uint entry_index = static_cast<uint>(entries.size());
        entries.push_back({guid, type, string_index, dependencies, cooked_index});
        guid_to_entry_index[guid] = entry_index;
    }

    if (string_index != 0xFFFFFFFF) {
        path_to_guid[string_table[string_index]] = guid;
    }
    if (cooked_index != 0xFFFFFFFF) {
        path_to_guid[string_table[cooked_index]] = guid;
    }
    dirty = true;
}

bool AssetRegistry::is_guid_available(AssetID guid, StringView expected_path) const
{
    if (guid == 0) return false;
    auto it = guid_to_entry_index.find(guid);
    if (it == guid_to_entry_index.end()) return true;
    if (!expected_path.empty()) {
        uint path_idx = entries[it->second].path;
        if (path_idx < string_table.size() && string_table[path_idx] == expected_path) {
            return true;
        }
        uint cooked_idx = entries[it->second].cooked_path;
        if (cooked_idx != 0xFFFFFFFF && cooked_idx < string_table.size() && string_table[cooked_idx] == expected_path) {
            return true;
        }
    }
    return false;
}

void AssetRegistry::remove(AssetID guid)
{
    auto it = guid_to_entry_index.find(guid);
    if (it == guid_to_entry_index.end()) {
        return;
    }

    uint entry_index = it->second;
    if (entries[entry_index].path < string_table.size()) {
        path_to_guid.erase(string_table[entries[entry_index].path]);
    }
    if (entries[entry_index].cooked_path != 0xFFFFFFFF && entries[entry_index].cooked_path < string_table.size()) {
        path_to_guid.erase(string_table[entries[entry_index].cooked_path]);
    }
    guid_to_entry_index.erase(it);

    if (entry_index + 1 < entries.size()) {
        entries[entry_index]                           = std::move(entries.back());
        guid_to_entry_index[entries[entry_index].guid] = entry_index;
    }
    entries.pop_back();

    dirty = true;
}

void AssetRegistry::remove(StringView path)
{
    auto it = path_to_guid.find(path);
    if (it != path_to_guid.end()) {
        remove(it->second);
    }
}

StringView AssetRegistry::get_path(AssetID guid) const
{
    auto it = guid_to_entry_index.find(guid);
    if (it != guid_to_entry_index.end()) {
        return string_table[entries[it->second].path];
    }
    return "";
}

StringView AssetRegistry::get_cooked_path(AssetID guid) const
{
    auto it = guid_to_entry_index.find(guid);
    if (it != guid_to_entry_index.end()) {
        uint cooked_idx = entries[it->second].cooked_path;
        if (cooked_idx != 0xFFFFFFFF && cooked_idx < string_table.size()) {
            return string_table[cooked_idx];
        }
    }
    return "";
}

bool AssetRegistry::has_cooked_path(AssetID guid) const
{
    return !get_cooked_path(guid).empty();
}

StringView AssetRegistry::get_load_path(AssetID guid) const
{
    auto cooked = get_cooked_path(guid);
    if (!cooked.empty()) {
        return cooked;
    }
    return get_path(guid);
}

AssetID AssetRegistry::get_guid(StringView path) const
{
    if (path.empty()) return 0;

    auto it = path_to_guid.find(path);
    if (it != path_to_guid.end()) {
        return it->second;
    }
    return 0;
}

AssetTypeID AssetRegistry::get_type(AssetID guid) const
{
    auto it = guid_to_entry_index.find(guid);
    if (it != guid_to_entry_index.end()) {
        return entries[it->second].type;
    }
    return 0;
}

Vector<AssetID> AssetRegistry::get_dependencies(AssetID guid) const
{
    auto it = guid_to_entry_index.find(guid);
    if (it != guid_to_entry_index.end()) {
        return entries[it->second].dependencies;
    }
    return {};
}

AssetID AssetRegistry::generate_guid()
{
    AssetID guid;
    do {
        guid = random_guid();
    } while (guid == 0 || guid_to_entry_index.find(guid) != guid_to_entry_index.end());
    return guid;
}

void AssetRegistry::build_lookup_tables()
{
    guid_to_entry_index.clear();
    path_to_guid.clear();
    for (uint i = 0; i < entries.size(); ++i) {
        guid_to_entry_index[entries[i].guid] = i;
        if (entries[i].path < string_table.size()) {
            path_to_guid[string_table[entries[i].path]] = entries[i].guid;
        }
        if (entries[i].cooked_path != 0xFFFFFFFF && entries[i].cooked_path < string_table.size()) {
            path_to_guid[string_table[entries[i].cooked_path]] = entries[i].guid;
        }
    }
}
