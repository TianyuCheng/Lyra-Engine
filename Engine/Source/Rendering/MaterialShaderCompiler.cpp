#include <thread>
#include <fstream>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

static constexpr uint kLayoutCacheMagic   = 0x4C594D4Cu; // 'LYML'
static constexpr uint kLayoutCacheVersion = 1u;

static TextureAssetHandle resolve_transitional_texture(const MaterialAsset& material, StringView name)
{
    if (name == "base_color_tex" || name == "albedo_map") return material.albedo_map;
    if (name == "normal_tex" || name == "normal_map") return material.normal_map;
    if (name == "metallic_roughness_tex" || name == "metallic_roughness_map") return material.metallic_roughness_map;
    if (name == "emissive_tex" || name == "emissive_map") return material.emissive_map;
    if (name == "occlusion_tex" || name == "occlusion_map") return material.occlusion_map;
    return {};
}

static Optional<MaterialParamValue> resolve_transitional_param(const MaterialAsset& material, StringView name)
{
    if (name == "base_color") return MaterialParamValue(material.base_color_factor);
    if (name == "emissive") return MaterialParamValue(material.emissive_factor);
    if (name == "metallic") return MaterialParamValue(material.metallic_factor);
    if (name == "roughness") return MaterialParamValue(material.roughness_factor);
    if (name == "clear_coat") return MaterialParamValue(material.clear_coat_factor);
    if (name == "clear_coat_roughness") return MaterialParamValue(material.clear_coat_roughness > 0.0f ? material.clear_coat_roughness : 0.04f);
    if (name == "occlusion") return MaterialParamValue(material.occlusion_strength);
    if (name == "alpha_cutoff") return MaterialParamValue(material.alpha_cutoff);
    if (name == "normal_scale") return MaterialParamValue(material.normal_scale);
    if (name == "subsurface_color") return MaterialParamValue(Vector4(material.custom_data.x, material.custom_data.y, material.custom_data.z, 0.0f));
    if (name == "subsurface_radius") return MaterialParamValue(material.custom_data.w);
    return std::nullopt;
}

static ulong current_pid()
{
#ifdef _WIN32
    return static_cast<ulong>(_getpid());
#else
    return static_cast<ulong>(getpid());
#endif
}

static bool load_cached_struct_layout(const Path& file_path, ShaderStructLayout& out_layout)
{
    std::error_code ec;
    if (!fs::exists(file_path, ec)) return false;

    std::ifstream in(file_path, std::ios::binary);
    if (!in.is_open()) return false;

    auto read_pod = [&](auto& v) -> bool {
        return static_cast<bool>(in.read(reinterpret_cast<char*>(&v), sizeof(v)));
    };

    uint magic       = 0;
    uint version     = 0;
    uint struct_size = 0;
    uint field_count = 0;
    if (!read_pod(magic) || !read_pod(version) || !read_pod(struct_size) || !read_pod(field_count)) return false;
    if (magic != kLayoutCacheMagic || version != kLayoutCacheVersion || field_count > 1024) return false;

    ShaderStructLayout layout{};
    layout.size = struct_size;
    layout.fields.reserve(field_count);
    for (uint i = 0; i < field_count; ++i) {
        uint  name_len  = 0;
        uint  type_val  = 0;
        uint  offset    = 0;
        uint  size      = 0;
        ubyte has_range = 0;
        float range_min = 0.0f;
        float range_max = 1.0f;
        if (!read_pod(name_len) || name_len > 1024) return false;

        ShaderParamField f{};
        f.name.resize(name_len);
        if (name_len > 0 && !in.read(f.name.data(), name_len)) return false;
        if (!read_pod(type_val) || !read_pod(offset) || !read_pod(size) ||
            !read_pod(has_range) || !read_pod(range_min) || !read_pod(range_max)) {
            return false;
        }
        f.type      = static_cast<ShaderParamType>(type_val);
        f.offset    = offset;
        f.size      = size;
        f.has_range = (has_range != 0);
        f.range_min = range_min;
        f.range_max = range_max;
        layout.fields.push_back(std::move(f));
    }

    out_layout = std::move(layout);
    return true;
}

static void store_cached_struct_layout(const Path& file_path, const ShaderStructLayout& layout)
{
    std::error_code ec;
    fs::create_directories(file_path.parent_path(), ec);
    if (ec) return;

    auto tid      = std::hash<std::thread::id>{}(std::this_thread::get_id());
    Path tmp_path = file_path;
    tmp_path += ".tmp." + std::to_string(current_pid()) + "." + std::to_string(tid);

    {
        std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return;

        auto write_pod = [&](const auto& v) {
            out.write(reinterpret_cast<const char*>(&v), sizeof(v));
        };

        uint field_count = static_cast<uint>(layout.fields.size());
        write_pod(kLayoutCacheMagic);
        write_pod(kLayoutCacheVersion);
        write_pod(static_cast<uint>(layout.size));
        write_pod(field_count);
        for (const auto& f : layout.fields) {
            uint  name_len  = static_cast<uint>(f.name.size());
            uint  type_val  = static_cast<uint>(f.type);
            uint  offset    = static_cast<uint>(f.offset);
            uint  size      = static_cast<uint>(f.size);
            ubyte has_range = f.has_range ? 1u : 0u;
            write_pod(name_len);
            if (name_len > 0) out.write(f.name.data(), name_len);
            write_pod(type_val);
            write_pod(offset);
            write_pod(size);
            write_pod(has_range);
            write_pod(f.range_min);
            write_pod(f.range_max);
        }
        if (!out.good()) {
            out.close();
            fs::remove(tmp_path, ec);
            return;
        }
    }

    fs::rename(tmp_path, file_path, ec);
    if (ec) {
        fs::remove(tmp_path, ec);
    }
}

struct MaterialPassSource
{
    String name;
    String path;
    String source;

    CompileDescriptor descriptor() const
    {
        return {.module = name.c_str(), .path = path.c_str(), .source = source.c_str()};
    }
};

static MaterialPassSource make_pass_source(
    Compiler                compiler,
    ShaderCache*            cache,
    FileLoader*             loader,
    CompileTarget           target,
    MaterialPassKind        pass,
    const ShadingModelInfo& info)
{
    // Lazily populate and cache reflected Params layout on ShadingModelRegistry (and disk via ShaderCache)
    if (info.params.empty() && info.id != 0) {
        const String mat_mod  = MaterialShaderCompiler::slang_module_name(info.shader_module_path);
        const String mat_type = info.struct_name.empty() ? String("StandardMaterial") : info.struct_name;

        Path layout_cache_path;
        bool use_disk_cache = (cache && cache->is_enabled());
        if (use_disk_cache) {
            Hash128 hash;
            hash.mix_str(mat_mod);
            hash.mix_str(mat_type);
            const String mod_name = "_lyra_mat_refl_" + hash.hex();
            const String mod_path = mod_name + ".slang";

            String src;
            src += "module " + mod_name + ";\n";
            src += "import lyra;\n";
            src += "import " + mat_mod + ";\n";
            src += "[[lyra::binding(0, 0)]]\n";
            src += "public StructuredBuffer<" + mat_type + ".Params> _lyra_params;\n";
            src += "[shader(\"compute\")]\n";
            src += "[numthreads(1, 1, 1)]\n";
            src += "public void _lyra_reflect() {}\n";

            CompileDescriptor desc{};
            desc.module = mod_name.c_str();
            desc.path   = mod_path.c_str();
            desc.source = src.c_str();

            constexpr StringView entries[] = {"_lyra_reflect"};
            if (auto key = cache->compute_key(loader, target, desc, entries)) {
                layout_cache_path = cache->cache_dir() / "layouts" / (*key + ".layout");
            }
        }

        ShaderStructLayout cached_layout{};
        if (!layout_cache_path.empty() && load_cached_struct_layout(layout_cache_path, cached_layout)) {
            ShadingModelRegistry::set_params_layout(info.id, cached_layout);
        } else if (auto layout = MaterialShaderCompiler::reflect_params_layout(compiler, info)) {
            ShadingModelRegistry::set_params_layout(info.id, *layout);
            if (!layout_cache_path.empty() && !cache->is_read_only()) {
                store_cached_struct_layout(layout_cache_path, *layout);
            }
        }
    }

    auto    body = MaterialShaderCompiler::generate_pass_shim(pass, info);
    Hash128 hash;
    hash.mix_str(body);
    String name = "_lyra_mat_pass_" + hash.hex();
    return {name, name + ".slang", "module " + name + ";\n" + body};
}

String MaterialShaderCompiler::slang_module_name(const Path& shader_path)
{
    String s = shader_path.generic_string();

    auto marker = s.find("Shaders/");
    if (marker != String::npos) {
        s = s.substr(marker + 8);
    } else {
        auto scheme = s.find("://");
        if (scheme != String::npos) {
            s = s.substr(scheme + 3);
        }
    }

    if (s.ends_with(".slang")) {
        s.resize(s.size() - 6);
    }

    for (char& c : s) {
        if (c == '/' || c == '\\') c = '.';
    }
    return s;
}

String MaterialShaderCompiler::generate_pass_shim(MaterialPassKind pass, const ShadingModelInfo& info)
{
    const String mat_mod  = slang_module_name(info.shader_module_path);
    const String mat_type = info.struct_name.empty() ? String("StandardMaterial") : info.struct_name;

    String src;
    switch (pass) {
        case MaterialPassKind::FORWARD:
            src += "import Forward.Forward;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"vertex\")]\n";
            src += "public VertexOutput vsmain(uint vertex_id : SV_VertexID)\n";
            src += "{\n";
            src += "    return forward_vsmain_material<" + mat_type + ">(vertex_id);\n";
            src += "}\n\n";
            src += "[shader(\"fragment\")]\n";
            src += "public float4 fsmain(VertexOutput input) : SV_Target\n";
            src += "{\n";
            src += "    return evaluate_forward_material<" + mat_type + ">(input);\n";
            src += "}\n";
            break;

        case MaterialPassKind::VIS_TILE:
            src += "import GPUDriven.VisibilityShadingCompute;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"compute\")]\n";
            src += "[numthreads(8, 8, 1)]\n";
            src += "public void csmain(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)\n";
            src += "{\n";
            src += "    evaluate_visibility_tile_material<" + mat_type + ">(gid, gtid);\n";
            src += "}\n";
            break;

        case MaterialPassKind::VIS_GBUFFER:
            src += "import GPUDriven.VisibilityGBuffer;\n";
            src += "import GPUDriven.VisibilityShadingCommon;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"vertex\")]\n";
            src += "public VisGBufferVertexOutput vsmain(uint vertex_id : SV_VertexID)\n";
            src += "{\n";
            src += "    return vis_gbuffer_vsmain(vertex_id);\n";
            src += "}\n\n";
            src += "[shader(\"fragment\")]\n";
            src += "public VisGBufferOutput fsmain(VisGBufferVertexOutput input)\n";
            src += "{\n";
            src += "    return evaluate_visibility_gbuffer_material<" + mat_type + ">(input);\n";
            src += "}\n";
            break;

        case MaterialPassKind::DEFERRED_TILE:
            src += "import Deferred.DeferredLightingCompute;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"compute\")]\n";
            src += "[numthreads(8, 8, 1)]\n";
            src += "public void csmain(uint3 gid : SV_GroupID, uint3 gtid : SV_GroupThreadID)\n";
            src += "{\n";
            src += "    evaluate_deferred_tile_material<" + mat_type + ">(gid, gtid);\n";
            src += "}\n";
            break;

        case MaterialPassKind::PATHTRACER:
            src += "import PathTracer.PathTracerMaterial;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"compute\")]\n";
            src += "[numthreads(8, 8, 1)]\n";
            src += "public void csmain(uint3 tid : SV_DispatchThreadID)\n";
            src += "{\n";
            src += "    evaluate_pathtracer_material<" + mat_type + ">(tid);\n";
            src += "}\n";
            break;

        case MaterialPassKind::SHADOW:
            src += "import Forward.Forward;\n";
            src += "import " + mat_mod + ";\n\n";
            src += "[shader(\"vertex\")]\n";
            src += "public VertexOutput vsmain(uint vertex_id : SV_VertexID)\n";
            src += "{\n";
            src += "    return forward_vsmain_material<" + mat_type + ">(vertex_id);\n";
            src += "}\n";
            break;
    }

    return src;
}

Result<ShaderStructLayout> MaterialShaderCompiler::reflect_params_layout(
    Compiler                compiler,
    const ShadingModelInfo& info)
{
    if (!compiler.handle.valid()) {
        return make_unexpected("Invalid Compiler handle.");
    }

    const String mat_mod  = slang_module_name(info.shader_module_path);
    const String mat_type = info.struct_name.empty() ? String("StandardMaterial") : info.struct_name;

    Hash128 hash;
    hash.mix_str(mat_mod);
    hash.mix_str(mat_type);
    const String mod_name = "_lyra_mat_refl_" + hash.hex();
    const String mod_path = mod_name + ".slang";

    String src;
    src += "module " + mod_name + ";\n";
    src += "import lyra;\n";
    src += "import " + mat_mod + ";\n";
    src += "[[lyra::binding(0, 0)]]\n";
    src += "public StructuredBuffer<" + mat_type + ".Params> _lyra_params;\n";
    src += "[shader(\"compute\")]\n";
    src += "[numthreads(1, 1, 1)]\n";
    src += "public void _lyra_reflect() {}\n";

    CompileDescriptor desc{};
    desc.module = mod_name.c_str();
    desc.path   = mod_path.c_str();
    desc.source = src.c_str();

    auto mod = compiler.compile(desc);
    if (!mod) {
        return make_unexpected(mod.error());
    }

    auto refl = compiler.reflect({{*mod, "_lyra_reflect"}});
    if (!refl) {
        return make_unexpected(refl.error());
    }

    return (*refl)->get_struct_layout("_lyra_params");
}

Result<Own<ShaderModule>> MaterialShaderCompiler::specialize_pass(
    Compiler compiler, MaterialPassKind pass, const ShadingModelInfo& info)
{
    if (!compiler.handle.valid()) return make_unexpected("Invalid Compiler handle.");
    auto source = make_pass_source(compiler, nullptr, nullptr, CompileTarget::AUTO, pass, info);
    return compiler.compile(source.descriptor());
}

Result<ShaderAsset> MaterialShaderCompiler::specialize_asset(
    Compiler compiler, ShaderCache* cache, FileLoader* loader, CompileTarget target,
    MaterialPassKind pass, const ShadingModelInfo& info)
{
    if (!compiler.handle.valid()) return make_unexpected("Invalid Compiler handle.");
    auto                 source    = make_pass_source(compiler, cache, loader, target, pass, info);
    constexpr StringView render[]  = {"vsmain", "fsmain"};
    constexpr StringView compute[] = {"csmain"};
    View<StringView>     entries   = compute;
    if (pass == MaterialPassKind::FORWARD || pass == MaterialPassKind::VIS_GBUFFER) entries = render;
    if (pass == MaterialPassKind::SHADOW) entries = View<StringView>(render).first(1);
    return ShaderCache::compile(cache, compiler, loader, target, source.descriptor(), entries);
}

Vector<uint8_t> MaterialShaderCompiler::pack_params(
    const MaterialAsset&        material,
    View<ShaderParamField>      fields,
    uint                        params_size,
    const MaterialTextureTable* textures)
{
    const uint      buf_size = (params_size + 15u) & ~15u;
    Vector<uint8_t> out(buf_size, 0u);
    if (buf_size == 0) {
        return out;
    }

    auto write_bytes = [&](uint offset, const void* src, usize bytes) {
        if (offset + bytes <= out.size()) {
            std::memcpy(out.data() + offset, src, bytes);
        }
    };

    for (const auto& field : fields) {
        if (field.type == ShaderParamType::TEXTURE_2D || field.type == ShaderParamType::TEXTURE_CUBE) {
            MaterialTextureHandle handle{};
            auto                  tex = material.get_texture(field.name);
            if (!tex.valid()) {
                tex = resolve_transitional_texture(material, field.name);
            }
            if (tex.valid() && textures) {
                handle.index = textures->lookup(tex.guid);
            }
            write_bytes(field.offset, &handle, sizeof(MaterialTextureHandle));
            continue;
        }

        Optional<MaterialParamValue> fallback_val;
        const MaterialParamValue*    val_ptr = nullptr;
        if (auto it = material.params.find(field.name); it != material.params.end()) {
            val_ptr = &it->second;
        } else {
            fallback_val = resolve_transitional_param(material, field.name);
            if (fallback_val) {
                val_ptr = &(*fallback_val);
            }
        }
        if (!val_ptr) {
            continue;
        }

        const auto& val = *val_ptr;
        switch (field.type) {
            case ShaderParamType::BOOL:
                if (auto b = std::get_if<bool>(&val)) {
                    uint u = *b ? 1u : 0u;
                    write_bytes(field.offset, &u, sizeof(uint));
                }
                break;
            case ShaderParamType::INT:
                if (auto v = std::get_if<int>(&val)) write_bytes(field.offset, v, sizeof(int));
                break;
            case ShaderParamType::UINT:
                if (auto v = std::get_if<uint>(&val)) write_bytes(field.offset, v, sizeof(uint));
                break;
            case ShaderParamType::FLOAT:
                if (auto v = std::get_if<float>(&val)) write_bytes(field.offset, v, sizeof(float));
                break;
            case ShaderParamType::FLOAT2:
                if (auto v = std::get_if<Vector2>(&val)) write_bytes(field.offset, v, sizeof(Vector2));
                break;
            case ShaderParamType::FLOAT3:
                if (auto v = std::get_if<Vector3>(&val)) write_bytes(field.offset, v, sizeof(Vector3));
                break;
            case ShaderParamType::FLOAT4:
                if (auto v4 = std::get_if<Vector4>(&val)) {
                    write_bytes(field.offset, v4, sizeof(Vector4));
                } else if (auto v3 = std::get_if<Vector3>(&val)) {
                    Vector4 promoted(*v3, 0.0f);
                    write_bytes(field.offset, &promoted, sizeof(Vector4));
                }
                break;
            case ShaderParamType::MAT4:
                if (auto v = std::get_if<Matrix4x4>(&val)) write_bytes(field.offset, v, sizeof(Matrix4x4));
                break;
            default:
                break;
        }
    }

    return out;
}

Vector<uint8_t> MaterialShaderCompiler::pack_params(
    const MaterialAsset&        material,
    const MaterialShaderAsset&  shader,
    const MaterialTextureTable* textures)
{
    return pack_params(material, shader.params, shader.params_size, textures);
}

Vector<uint8_t> MaterialShaderCompiler::pack_params(
    const MaterialAsset&        material,
    const ShadingModelInfo&     info,
    const MaterialTextureTable* textures)
{
    return pack_params(material, info.params, info.params_size, textures);
}

auto MaterialShaderCompiler::pack_material_params(
    ShadingModelID        model_id,
    const MaterialParams& mp,
    Vector<uint8_t>&      out_buffer) -> uint
{
    auto info = ShadingModelRegistry::get_model(model_id);
    if (!info || info->params.empty()) {
        return append_packed_params({}, out_buffer);
    }

    MaterialAsset tmp{};
    tmp.set("base_color", mp.base_color);
    tmp.set("emissive", mp.emissive);
    tmp.set("metallic", mp.metallic);
    tmp.set("roughness", mp.roughness);
    tmp.set("clear_coat", mp.clear_coat);
    tmp.set("clear_coat_roughness", mp.clear_coat_roughness > 0.0f ? mp.clear_coat_roughness : 0.04f);
    tmp.set("occlusion", 1.0f);
    tmp.set("alpha_cutoff", mp.alpha_cutoff);
    tmp.set("normal_scale", 1.0f);
    tmp.set("subsurface_color", Vector4(mp.custom_data.x, mp.custom_data.y, mp.custom_data.z, 0.0f));
    tmp.set("subsurface_radius", mp.custom_data.w);

    auto packed = pack_params(tmp, *info);
    return append_packed_params(packed, out_buffer);
}

auto MaterialShaderCompiler::append_packed_params(
    View<uint8_t>    bytes,
    Vector<uint8_t>& out_buffer) -> uint
{
    const uint offset = static_cast<uint>((out_buffer.size() + 15u) & ~15u);
    out_buffer.resize(offset + ((bytes.size() + 15u) & ~15u), 0);
    if (!bytes.empty()) {
        std::memcpy(out_buffer.data() + offset, bytes.data(), bytes.size());
    }
    return offset;
}
