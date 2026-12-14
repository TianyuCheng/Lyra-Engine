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

static void register_model_unlocked(ShadingModelInfo info)
{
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

static void register_builtin_models_unlocked()
{
    // register built-in default models as first-class citizens matching sys://Shading/*.matshader
    register_model_unlocked(ShadingModelInfo{
        .id                 = BuiltinShadingModels::STANDARD,
        .shader_id          = "lyra:Standard",
        .name               = "Standard",
        .shader_module_path = "sys://Shaders/Shading/Standard.slang",
        .struct_name        = "StandardMaterial",
    });

    register_model_unlocked(ShadingModelInfo{
        .id                 = BuiltinShadingModels::CLEARCOAT,
        .shader_id          = "lyra:Clearcoat",
        .name               = "Clearcoat",
        .shader_module_path = "sys://Shaders/Shading/Clearcoat.slang",
        .struct_name        = "ClearcoatMaterial",
    });

    register_model_unlocked(ShadingModelInfo{
        .id                 = BuiltinShadingModels::SUBSURFACE,
        .shader_id          = "lyra:Subsurface",
        .name               = "Subsurface",
        .shader_module_path = "sys://Shaders/Shading/Subsurface.slang",
        .struct_name        = "SubsurfaceMaterial",
    });

    register_model_unlocked(ShadingModelInfo{
        .id                 = BuiltinShadingModels::UNLIT,
        .shader_id          = "lyra:Unlit",
        .name               = "Unlit",
        .shader_module_path = "sys://Shaders/Shading/Unlit.slang",
        .struct_name        = "UnlitMaterial",
    });
}

void ShadingModelRegistry::init()
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (g_initialized) {
        return;
    }
    register_builtin_models_unlocked();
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
        register_builtin_models_unlocked();
        g_initialized = true;
    }
    register_model_unlocked(info);
}

ShadingModelInfo ShadingModelRegistry::register_matshader(ShadingModelID id, const MaterialShaderAsset& asset)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_builtin_models_unlocked();
        g_initialized = true;
    }

    ShadingModelInfo info{};
    info.id                 = id;
    info.shader_id          = asset.shader_id;
    info.name               = asset.shader_name;
    info.shader_module_path = asset.shader_module;
    info.struct_name        = asset.shader_type;
    info.params_size        = asset.params_size;
    info.params             = asset.params;
    register_model_unlocked(info);
    return g_models[id];
}

Optional<ShadingModelInfo> ShadingModelRegistry::get_model(ShadingModelID id)
{
    LockGuard<Mutex> lock(g_registry_mutex);
    if (!g_initialized) {
        register_builtin_models_unlocked();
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
        register_builtin_models_unlocked();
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
        register_builtin_models_unlocked();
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
        register_builtin_models_unlocked();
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
        register_builtin_models_unlocked();
        g_initialized = true;
    }

    Vector<ShadingModelInfo> result;
    result.reserve(g_models.size());
    for (const auto& [_, info] : g_models) {
        result.push_back(info);
    }
    return result;
}
