#include <thread>
#include <fstream>
#include <algorithm>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include <Lyra/Compiler/SLCAPI.h>
#include <Lyra/FileSystem/VFSPath.h>
#include <Lyra/Compiler/ShaderCache.h>

#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Logger.h>
#include <Lyra/Utilities/AppPaths.h>

using namespace lyra;

static ulong current_process_id()
{
#ifdef _WIN32
    return static_cast<ulong>(_getpid());
#else
    return static_cast<ulong>(getpid());
#endif
}

static Optional<String> read_shader_source(FileLoader* loader, const String& path)
{
    if (loader && path.find("://") != String::npos) {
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

static String parent_dir_of(StringView path)
{
    auto pos = path.find_last_of("/\\");
    if (pos == StringView::npos) {
        return "";
    }
    return String(path.substr(0, pos));
}

static String join_shader_path(StringView base_dir, StringView rel)
{
    if (base_dir.empty() || VFSPath::has_protocol(rel) || rel.starts_with("/")) {
        return String(rel);
    }
    return String(base_dir) + "/" + String(rel);
}

static Optional<StringView> extract_delimited(StringView text, char open, char close)
{
    auto p1 = text.find(open);
    auto p2 = (p1 != StringView::npos) ? text.find(close, p1 + 1) : StringView::npos;
    if (p1 != StringView::npos && p2 != StringView::npos && p2 > p1 + 1) {
        return text.substr(p1 + 1, p2 - p1 - 1);
    }
    return std::nullopt;
}

static Vector<String> extract_dependencies(StringView source)
{
    Vector<String> deps;

    usize pos = 0;
    while (pos < source.size()) {
        auto line_end = source.find('\n', pos);
        if (line_end == StringView::npos) {
            line_end = source.size();
        }
        auto line = trim_whitespace(source.substr(pos, line_end - pos));

        pos = line_end + 1;

        if (line.empty()) continue;

        // match #include "..." or #include <...>
        if (line.starts_with("#include")) {
            if (auto inc = extract_delimited(line, '"', '"')) {
                deps.push_back(String(*inc));
            } else if (auto sys_inc = extract_delimited(line, '<', '>')) {
                deps.push_back(String(*sys_inc));
            }
            continue;
        }

        // match slang `import Foo.Bar;` -> `Foo/Bar.slang`
        if (line.starts_with("import ")) {
            auto rest = line.substr(7);
            auto semi = rest.find(';');
            if (semi != StringView::npos) {
                auto mod = trim_whitespace(rest.substr(0, semi));
                if (!mod.empty()) {
                    String rel(mod);
                    std::replace(rel.begin(), rel.end(), '.', '/');
                    rel += ".slang";
                    deps.push_back(std::move(rel));
                }
            }
        }
    }
    return deps;
}

static bool collect_shader_sources(
    FileLoader*                        loader,
    const String&                      path,
    const Vector<String>&              search_dirs,
    HashSet<String>&                   visited,
    Vector<std::pair<String, String>>& out_sources,
    Optional<String>                   src)
{
    if (visited.contains(path)) return true;
    if (!src) return false;
    visited.insert(path);

    auto deps = extract_dependencies(*src);
    auto dir  = parent_dir_of(path);
    out_sources.emplace_back(path, std::move(*src));

    for (const auto& dep : deps) {
        // The built-in lyra module is covered by the compiler tag.
        if (dep == "lyra.slang") continue;
        auto candidate = join_shader_path(dir, dep);
        if (visited.contains(candidate)) continue;
        auto dependency = read_shader_source(loader, candidate);
        if (!dependency) {
            for (const auto& search_dir : search_dirs) {
                candidate = join_shader_path(search_dir, dep);
                if (visited.contains(candidate)) break;
                dependency = read_shader_source(loader, candidate);
                if (dependency) break;
            }
        }
        // Never persist a variant whose transitive sources could not be hashed.
        if (!collect_shader_sources(loader, candidate, search_dirs, visited, out_sources, std::move(dependency))) {
            return false;
        }
    }
    return true;
}

ShaderCache::ShaderCache(const ShaderCacheDescriptor& descriptor)
    : root_dir(descriptor.cache_dir.empty() ? default_cache_dir() : descriptor.cache_dir),
      search_dirs(descriptor.search_dirs),
      compiler_tag(descriptor.compiler_tag),
      compile_flags(descriptor.compile_flags),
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
    FileLoader*              loader,
    CompileTarget            target,
    const CompileDescriptor& desc,
    View<StringView>         entry_points) const
{
    HashSet<String>                   visited;
    Vector<std::pair<String, String>> sources;

    auto module_path = desc.path ? desc.path : "";
    auto defines     = desc.defines;
    auto source      = desc.source && *desc.source ? Optional<String>(desc.source) : read_shader_source(loader, module_path);
    if (!collect_shader_sources(loader, module_path, search_dirs, visited, sources, std::move(source))) {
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

    String effective_tag = compiler_tag;
    if ((effective_tag.empty() || effective_tag == "Slang") && Compiler::is_initialized()) {
        if (auto api = Compiler::api(); api && api->get_cache_tag) {
            if (CString tag = api->get_cache_tag(); tag && tag[0] != '\0') {
                effective_tag = tag;
            }
        }
    }

    Hash128 hasher;
    hasher.mix_u32(ShaderAsset::VERSION);
    if (desc.source || desc.module) {
        hasher.mix_str(desc.source ? "inline" : "named");
        hasher.mix_str(desc.module ? desc.module : "");
        hasher.mix_str(module_path);
    }
    hasher.mix_str(effective_tag);
    hasher.mix_u32(compile_flags.value);
    hasher.mix_u32(static_cast<uint>(target));

    hasher.mix_u32(static_cast<uint>(entry_points.size()));
    for (const auto& ep : entry_points) {
        hasher.mix_str(ep);
    }

    hasher.mix_u32(static_cast<uint>(sorted_defines.size()));
    for (const auto& def : sorted_defines) {
        hasher.mix_str(def.key);
        hasher.mix_str(def.value);
    }

    hasher.mix_u32(static_cast<uint>(sources.size()));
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

    auto pid      = current_process_id();
    auto tid      = std::hash<std::thread::id>{}(std::this_thread::get_id());
    auto tmp_file = subdir / (String(key) + ".shader.tmp." + std::to_string(pid) + "." + std::to_string(tid));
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

Result<void> ShaderCache::clear() const
{
    if (read_only) {
        return {};
    }

    LockGuard<Mutex> lock(mutex);

    std::error_code ec;
    if (fs::exists(root_dir, ec)) {
        fs::remove_all(root_dir, ec);
        if (ec) {
            return tl::make_unexpected("ShaderCache: failed clearing cache dir: " + ec.message());
        }
    }
    return {};
}

Result<ShaderAsset> ShaderCache::compile(
    ShaderCache*             cache,
    Compiler                 compiler,
    FileLoader*              loader,
    CompileTarget            target,
    const CompileDescriptor& cdesc,
    View<StringView>         entry_points)
{
    if (entry_points.empty()) {
        return tl::make_unexpected("ShaderCache: no entry points specified");
    }

    bool cacheable = cache && cache->enabled;

    // 1. try cache lookup if enabled
    Optional<String> key;
    if (cacheable) {
        auto key_res = cache->compute_key(loader, target, cdesc, entry_points);
        if (key_res) {
            key = *key_res;
            if (auto cached = cache->lookup(target, *key)) {
                return cached;
            }
        }
    }

    // 2. cache miss -> compile & reflect via Slang
    String path_str = cdesc.path ? cdesc.path : (cdesc.module ? cdesc.module : "<inline>");
    auto   desc     = cdesc;
    String inline_name;
    String inline_path;
    if (cdesc.source && *cdesc.source) {
        // Slang caches by name and path even when disk caching is disabled.
        if (key) {
            inline_name = "inline_" + *key;
        } else {
            Hash128 hash;
            hash.mix_str(path_str);
            hash.mix_str(cdesc.source);
            for (const auto& def : cdesc.defines) {
                hash.mix_str(def.key);
                hash.mix_str(def.value);
            }
            inline_name = "inline_" + hash.hex();
        }
        inline_path = join_shader_path(parent_dir_of(cdesc.path ? cdesc.path : ""), inline_name + ".slang");
        desc.module = inline_name.c_str();
        desc.path   = inline_path.c_str();
    }
    auto compiled_module = compiler.compile(desc);
    if (!compiled_module) {
        return tl::make_unexpected("failed to compile shader module '" + path_str + "': " + compiled_module.error());
    }

    Vector<String> ep_strings;
    ep_strings.reserve(entry_points.size());
    for (const auto& ep : entry_points) {
        ep_strings.emplace_back(ep);
    }
    ShaderAsset asset{};
    asset.target = target;

    Vector<ShaderEntryPoint> reflect_entries;
    reflect_entries.reserve(entry_points.size());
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

    auto inputs = (*reflection)->get_vertex_inputs();
    asset.vertex_inputs.assign(inputs.begin(), inputs.end());
    asset.immediate_size = (*reflection)->get_immediate_size().value_or(0);

    asset.bind_group_layouts.reserve(bg_layouts->size());
    for (const auto& bg_desc : *bg_layouts) {
        ShaderBindGroupLayoutInfo info{};
        info.label = bg_desc.label ? String(bg_desc.label) : String{};
        info.entries.assign(bg_desc.entries.begin(), bg_desc.entries.end());
        asset.bind_group_layouts.push_back(std::move(info));
    }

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

    // 3. persist to disk cache (best-effort)
    if (key && !cache->read_only) {
        auto store_res = cache->store(target, *key, asset);
        if (!store_res) {
            spdlog::warn("{}", store_res.error());
        }
    }

    return asset;
}
