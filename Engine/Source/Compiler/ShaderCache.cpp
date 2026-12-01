#include <algorithm>
#include <fstream>
#include <sstream>
#include <thread>

#include <Lyra/Utilities/AppPaths.h>
#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Compiler/ShaderCache.h>

using namespace lyra;

namespace
{
    auto read_shader_source(FileLoader* loader, const String& path) -> Optional<String>
    {
        if (loader) {
            auto data = loader->read<char>(path.c_str());
            if (data && !data->empty()) {
                usize len = data->size();
                if (data->back() == '\0') {
                    len--;
                }
                return String(data->data(), len);
            }
        }

        std::error_code ec;
        if (fs::exists(path, ec)) {
            std::ifstream file(path, std::ios::binary);
            if (file.is_open()) {
                std::ostringstream ss;
                ss << file.rdbuf();
                return ss.str();
            }
        }

        return std::nullopt;
    }

    auto parent_dir_of(StringView path) -> String
    {
        auto pos = path.find_last_of('/');
        if (pos == StringView::npos) {
            return "";
        }
        return String(path.substr(0, pos));
    }

    auto join_shader_path(StringView base_dir, StringView rel) -> String
    {
        if (base_dir.empty()) {
            return String(rel);
        }
        if (rel.find("://") != StringView::npos || rel.starts_with("/")) {
            return String(rel);
        }
        return String(base_dir) + "/" + String(rel);
    }

    auto extract_dependencies(StringView source) -> Vector<String>
    {
        Vector<String> deps;
        usize          pos = 0;
        while (pos < source.size()) {
            auto line_end = source.find('\n', pos);
            if (line_end == StringView::npos) {
                line_end = source.size();
            }
            auto line = source.substr(pos, line_end - pos);
            pos       = line_end + 1;

            // trim leading whitespace
            usize first = line.find_first_not_of(" \t\r");
            if (first == StringView::npos) continue;
            line = line.substr(first);

            // match #include "..." or #include <...>
            if (line.starts_with("#include")) {
                auto q1 = line.find('"');
                auto q2 = (q1 != StringView::npos) ? line.find('"', q1 + 1) : StringView::npos;
                if (q1 != StringView::npos && q2 != StringView::npos && q2 > q1 + 1) {
                    deps.push_back(String(line.substr(q1 + 1, q2 - q1 - 1)));
                    continue;
                }
                auto a1 = line.find('<');
                auto a2 = (a1 != StringView::npos) ? line.find('>', a1 + 1) : StringView::npos;
                if (a1 != StringView::npos && a2 != StringView::npos && a2 > a1 + 1) {
                    deps.push_back(String(line.substr(a1 + 1, a2 - a1 - 1)));
                    continue;
                }
            }

            // match slang `import Foo.Bar;` -> `Foo/Bar.slang`
            if (line.starts_with("import ")) {
                auto rest = line.substr(7);
                auto semi = rest.find(';');
                if (semi != StringView::npos) {
                    auto mod = rest.substr(0, semi);
                    auto s1  = mod.find_first_not_of(" \t");
                    auto s2  = mod.find_last_not_of(" \t");
                    if (s1 != StringView::npos && s2 != StringView::npos) {
                        String rel(mod.substr(s1, s2 - s1 + 1));
                        std::replace(rel.begin(), rel.end(), '.', '/');
                        rel += ".slang";
                        deps.push_back(std::move(rel));
                    }
                }
            }
        }
        return deps;
    }

    void collect_shader_sources(
        FileLoader*                        loader,
        const String&                      path,
        HashSet<String>&                   visited,
        Vector<std::pair<String, String>>& out_sources)
    {
        if (visited.contains(path)) return;
        visited.insert(path);

        auto src = read_shader_source(loader, path);
        if (!src) return;

        auto deps = extract_dependencies(*src);
        auto dir  = parent_dir_of(path);
        out_sources.push_back({path, *src});

        for (const auto& dep : deps) {
            auto candidate = join_shader_path(dir, dep);
            if (!visited.contains(candidate) && read_shader_source(loader, candidate).has_value()) {
                collect_shader_sources(loader, candidate, visited, out_sources);
                continue;
            }
            // fallback to common shader root search paths
            auto sys_candidate = String("sys://Shaders/") + dep;
            if (!visited.contains(sys_candidate) && read_shader_source(loader, sys_candidate).has_value()) {
                collect_shader_sources(loader, sys_candidate, visited, out_sources);
            }
        }
    }
} // namespace

ShaderCache::ShaderCache(const ShaderCacheDescriptor& descriptor)
    : root_dir(descriptor.cache_dir.empty() ? default_cache_dir() : descriptor.cache_dir),
      read_only(descriptor.read_only),
      enabled(descriptor.enabled)
{
}

Path ShaderCache::default_cache_dir()
{
    return user_cache_dir() / "Shaders";
}

StringView ShaderCache::target_subdir(CompileTarget target)
{
    // clang-format off
    switch (target) {
        case CompileTarget::MSL:   return "msl";
        case CompileTarget::DXIL:  return "dxil";
        case CompileTarget::SPIRV: return "spirv";
        case CompileTarget::HOST:  return "host";
        default:                   return "auto";
    }
    // clang-format on
}

Result<String> ShaderCache::compute_key(
    FileLoader*        loader,
    CompileTarget      target,
    StringView         module_path,
    View<ShaderDefine> defines,
    View<StringView>   entry_points) const
{
    HashSet<String>                   visited;
    Vector<std::pair<String, String>> sources;
    collect_shader_sources(loader, String(module_path), visited, sources);

    if (sources.empty()) {
        return tl::make_unexpected("ShaderCache: unable to read shader source '" + String(module_path) + "'");
    }

    // sort sources by path for deterministic hashing
    std::sort(sources.begin(), sources.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });

    // sort defines by key/value for order-independent hashing
    Vector<ShaderDefine> sorted_defines(defines.begin(), defines.end());
    std::sort(sorted_defines.begin(), sorted_defines.end(), [](const ShaderDefine& a, const ShaderDefine& b) {
        if (a.key != b.key) return a.key < b.key;
        return a.value < b.value;
    });

    Hash128 hasher;
    hasher.mix_u32(ShaderAsset::VERSION);
    hasher.mix_u32(static_cast<uint32_t>(target));

    hasher.mix_u32(static_cast<uint32_t>(entry_points.size()));
    for (const auto& ep : entry_points) {
        hasher.mix_str(ep);
    }

    hasher.mix_u32(static_cast<uint32_t>(sorted_defines.size()));
    for (const auto& def : sorted_defines) {
        hasher.mix_str(def.key);
        hasher.mix_str(def.value);
    }

    hasher.mix_u32(static_cast<uint32_t>(sources.size()));
    for (const auto& [path, content] : sources) {
        hasher.mix_str(path);
        hasher.mix_str(content);
    }

    return hasher.hex();
}

Result<ShaderAsset> ShaderCache::lookup(CompileTarget target, StringView key) const
{
    if (!enabled || key.empty()) {
        return tl::make_unexpected("ShaderCache: disabled or empty key");
    }

    LockGuard<Mutex> lock(mutex);

    auto cache_file = root_dir / String(target_subdir(target)) / (String(key) + ".shader");

    std::error_code ec;
    if (!fs::exists(cache_file, ec)) {
        return tl::make_unexpected("ShaderCache: miss");
    }

    std::ifstream file(cache_file, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        return tl::make_unexpected("ShaderCache: failed to open cached shader");
    }

    auto file_size = file.tellg();
    if (file_size <= 0) {
        return tl::make_unexpected("ShaderCache: empty cached shader");
    }
    file.seekg(0, std::ios::beg);

    Vector<uint8_t> bytes(static_cast<usize>(file_size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), file_size)) {
        return tl::make_unexpected("ShaderCache: failed to read cached shader");
    }

    return ShaderAsset::deserialize_binary(bytes.data(), bytes.size());
}

Result<void> ShaderCache::store(CompileTarget target, StringView key, const ShaderAsset& asset) const
{
    if (!enabled || read_only || key.empty() || !asset.valid()) {
        return {};
    }

    auto bytes = asset.serialize_binary();

    LockGuard<Mutex> lock(mutex);

    auto subdir = root_dir / String(target_subdir(target));

    std::error_code ec;
    fs::create_directories(subdir, ec);
    if (ec) {
        return tl::make_unexpected("ShaderCache: failed to create cache dir: " + ec.message());
    }

    auto tid      = std::hash<std::thread::id>{}(std::this_thread::get_id());
    auto tmp_file = subdir / (String(key) + ".shader.tmp." + std::to_string(tid));
    auto dst_file = subdir / (String(key) + ".shader");

    {
        std::ofstream file(tmp_file, std::ios::binary | std::ios::trunc);
        if (!file.is_open()) {
            return tl::make_unexpected("ShaderCache: failed to open temp cache file");
        }
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (file.fail()) {
            file.close();
            fs::remove(tmp_file, ec);
            return tl::make_unexpected("ShaderCache: failed writing temp cache file");
        }
    }

    fs::rename(tmp_file, dst_file, ec);
    if (ec) {
        fs::remove(tmp_file, ec);
        return tl::make_unexpected("ShaderCache: failed renaming temp cache file: " + ec.message());
    }

    return {};
}

Result<ShaderAsset> ShaderCache::get_or_compile(
    Compiler           compiler,
    FileLoader*        loader,
    CompileTarget      target,
    StringView         module_path,
    View<ShaderDefine> defines,
    View<StringView>   entry_points)
{
    if (entry_points.empty()) {
        return tl::make_unexpected("ShaderCache: no entry points specified");
    }

    // 1. try cache lookup if enabled
    Optional<String> key;
    if (enabled) {
        auto key_res = compute_key(loader, target, module_path, defines, entry_points);
        if (key_res) {
            key = *key_res;
            if (auto cached = lookup(target, *key)) {
                return cached;
            }
        }
    }

    // 2. cache miss -> compile & reflect via Slang
    String            path_str(module_path);
    CompileDescriptor cdesc{};
    cdesc.path    = path_str.c_str();
    cdesc.defines = defines;

    auto compiled_module = compiler.compile(cdesc);
    if (!compiled_module) {
        return tl::make_unexpected("failed to compile shader module '" + path_str + "': " + compiled_module.error());
    }

    Vector<String>           ep_strings;
    Vector<ShaderEntryPoint> reflect_entries;
    ep_strings.reserve(entry_points.size());
    reflect_entries.reserve(entry_points.size());
    for (const auto& ep : entry_points) {
        ep_strings.emplace_back(ep);
    }
    for (const auto& ep : ep_strings) {
        reflect_entries.push_back({**compiled_module, ep.c_str()});
    }

    auto reflection = compiler.reflect(reflect_entries);
    if (!reflection) {
        return tl::make_unexpected("shader reflection failed for '" + path_str + "': " + reflection.error());
    }

    auto bg_layouts = (*reflection)->get_bind_group_layouts();
    if (!bg_layouts) {
        return tl::make_unexpected("failed to get bind group layouts for '" + path_str + "': " + bg_layouts.error());
    }

    ShaderAsset asset{};
    asset.target         = target;
    asset.immediate_size = (*reflection)->get_immediate_size().value_or(0);

    asset.entries.reserve(ep_strings.size());
    for (const auto& ep : ep_strings) {
        auto blob = (*compiled_module)->get_shader_blob(ep.c_str());
        if (!blob || !blob->data || blob->size == 0) {
            return tl::make_unexpected("failed to extract shader blob for entry '" + ep + "' in '" + path_str + "'");
        }
        ShaderEntryBlob entry_blob{};
        entry_blob.entry_point = ep;
        entry_blob.bytecode.assign(blob->data, blob->data + blob->size);
        asset.entries.push_back(std::move(entry_blob));
    }

    asset.bind_group_layouts.reserve(bg_layouts->size());
    for (const auto& bg_desc : *bg_layouts) {
        ShaderBindGroupLayoutInfo info{};
        info.label = bg_desc.label ? String(bg_desc.label) : String{};
        info.entries.assign(bg_desc.entries.begin(), bg_desc.entries.end());
        asset.bind_group_layouts.push_back(std::move(info));
    }

    // 3. persist to disk cache (best-effort)
    if (key && enabled && !read_only) {
        auto store_res = store(target, *key, asset);
        if (!store_res) {
            spdlog::warn("{}", store_res.error());
        }
    }

    return asset;
}
