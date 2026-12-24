#include <Lyra/Utilities/Hash.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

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

static MaterialPassSource make_pass_source(Compiler compiler, MaterialPassKind pass, const ShadingModelInfo& info)
{
    // Lazily populate and cache reflected Params layout on ShadingModelRegistry
    if (info.params.empty() && info.id != 0) {
        if (auto layout = MaterialShaderCompiler::reflect_params_layout(compiler, info)) {
            ShadingModelRegistry::set_params_layout(info.id, *layout);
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
    auto source = make_pass_source(compiler, pass, info);
    return compiler.compile(source.descriptor());
}

Result<ShaderAsset> MaterialShaderCompiler::specialize_asset(
    Compiler compiler, ShaderCache* cache, FileLoader* loader, CompileTarget target,
    MaterialPassKind pass, const ShadingModelInfo& info)
{
    if (!compiler.handle.valid()) return make_unexpected("Invalid Compiler handle.");
    auto                 source    = make_pass_source(compiler, pass, info);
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
            if (tex.valid() && textures) {
                handle.index = textures->lookup(tex.guid);
            }
            write_bytes(field.offset, &handle, sizeof(MaterialTextureHandle));
            continue;
        }

        auto it = material.params.find(field.name);
        if (it == material.params.end()) {
            continue;
        }

        const auto& val = it->second;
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
