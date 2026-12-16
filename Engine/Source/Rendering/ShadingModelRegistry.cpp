#include <Lyra/Utilities/Sync.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

using namespace lyra;

static HashMap<ulong, ShadingModelInfo> g_models;
static HashMap<String, ShadingModelID>  g_shader_id_map;
static ushort                           g_next_slot = 0;

static Mutex g_registry_mutex;
static bool  g_initialized = false;

static ShadingModelID hash_shader_id(StringView shader_id)
{
    ulong hash = 14695981039346656037ull;
    for (char c : shader_id) {
        hash ^= static_cast<ulong>(static_cast<unsigned char>(c));
        hash *= 1099511628211ull;
    }
    return hash != 0 ? hash : 1ull;
}

static void register_model_unlocked(ShadingModelInfo info)
{
    if (info.id == 0 && !info.shader_id.empty()) {
        info.id = hash_shader_id(info.shader_id);
    }
    auto existing = g_models.find(info.id);
    if (existing != g_models.end()) {
        info.slot = existing->second.slot;
    } else {
        info.slot = g_next_slot++;
    }
    if (!info.shader_id.empty()) {
        g_shader_id_map[info.shader_id] = info.id;
    }
    g_models[info.id] = std::move(info);
}

static void register_directory_unlocked(const Path& shading_dir)
{
    std::error_code ec;
    if (!fs::exists(shading_dir, ec) || !fs::is_directory(shading_dir, ec)) {
        return;
    }

    Vector<Path> matshader_files;
    for (const auto& entry : fs::directory_iterator(shading_dir, ec)) {
        if (entry.is_regular_file() && entry.path().extension() == ".matshader") {
            matshader_files.push_back(entry.path());
        }
    }
    std::sort(matshader_files.begin(), matshader_files.end());

    MaterialValidationOptions opts{};
    for (const auto& file_path : matshader_files) {
        MaterialShaderAsset parsed{};
        auto                res = MaterialShaderAsset::validate_file(file_path, opts, &parsed);
        if (!res.ok()) {
            continue;
        }
        ShadingModelInfo info{};
        info.id                 = hash_shader_id(parsed.shader_id);
        info.shader_id          = parsed.shader_id;
        info.name               = parsed.shader_name;
        info.shader_module_path = parsed.shader_module;
        info.struct_name        = parsed.shader_type;
        info.params_size        = parsed.params_size;
        info.params             = parsed.params;
        register_model_unlocked(std::move(info));
    }
}

static void register_default_models_unlocked()
{
    for (const auto& candidate : {
             Path("Engine/Assets/Shading"),
             Path("../Engine/Assets/Shading"),
             Path("../../Engine/Assets/Shading"),
             Path("../../../Engine/Assets/Shading")}) {
        std::error_code ec;
        if (fs::exists(candidate, ec) && fs::is_directory(candidate, ec)) {
            register_directory_unlocked(fs::canonical(candidate, ec));
            break;
        }
    }
}

ShadingModelID ShadingModelRegistry::id_from_shader_id(StringView shader_id)
{
    return hash_shader_id(shader_id);
}

void ShadingModelRegistry::register_directory(const Path& shading_dir)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }
    register_directory_unlocked(shading_dir);
}

void ShadingModelRegistry::init()
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (g_initialized) {
        return;
    }
    register_default_models_unlocked();
    g_initialized = true;
}

void ShadingModelRegistry::shutdown()
{
    LockGuard<Mutex> lock(g_registry_mutex);
    g_models.clear();
    g_shader_id_map.clear();
    g_next_slot   = 0;
    g_initialized = false;
}

void ShadingModelRegistry::register_model(const ShadingModelInfo& info)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }
    register_model_unlocked(info);
}

ShadingModelInfo ShadingModelRegistry::register_matshader(ShadingModelID id, const MaterialShaderAsset& asset)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    ShadingModelInfo info{};
    info.id                 = id != 0 ? id : hash_shader_id(asset.shader_id);
    info.shader_id          = asset.shader_id;
    info.name               = asset.shader_name;
    info.shader_module_path = asset.shader_module;
    info.struct_name        = asset.shader_type;
    info.params_size        = asset.params_size;
    info.params             = asset.params;
    register_model_unlocked(info);
    return g_models[info.id];
}

Optional<ShadingModelInfo> ShadingModelRegistry::get_model(ShadingModelID id)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    auto it = g_models.find(id);
    if (it != g_models.end()) {
        return it->second;
    }
    return std::nullopt;
}

void ShadingModelRegistry::set_params_layout(ShadingModelID id, const ShaderStructLayout& layout)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    auto it = g_models.find(id);
    if (it != g_models.end()) {
        it->second.params_size = layout.size;
        it->second.params      = layout.fields;
    }
}

Optional<ShadingModelID> ShadingModelRegistry::resolve_id(StringView shader_id)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    auto it = g_shader_id_map.find(String(shader_id));
    if (it != g_shader_id_map.end()) {
        return it->second;
    }
    return std::nullopt;
}

ushort ShadingModelRegistry::get_slot(ShadingModelID id)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    auto it = g_models.find(id);
    if (it != g_models.end()) {
        return it->second.slot;
    }
    return 0;
}

Vector<ShadingModelInfo> ShadingModelRegistry::all_models()
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_default_models_unlocked();
        g_initialized = true;
    }

    Vector<ShadingModelInfo> result;
    result.reserve(g_models.size());
    for (const auto& [_, info] : g_models) {
        result.push_back(info);
    }
    return result;
}
