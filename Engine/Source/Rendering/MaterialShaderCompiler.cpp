#include <atomic>
#include <cstring>

#include <Lyra/Utilities/Math.h>
#include <Lyra/Rendering/MaterialShaderCompiler.h>

using namespace lyra;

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

Result<Own<ShaderModule>> MaterialShaderCompiler::specialize_pass(
    Compiler                compiler,
    MaterialPassKind        pass,
    const ShadingModelInfo& info)
{
    if (!compiler.handle.valid()) {
        return make_unexpected("Invalid Compiler handle.");
    }

    static std::atomic<uint64_t> s_shim_counter{0};
    const uint64_t               shim_id  = ++s_shim_counter;
    const String                 mod_name = "_lyra_mat_pass_" + std::to_string(static_cast<uint>(pass)) + "_" + std::to_string(shim_id);
    const String                 mod_path = mod_name + ".slang";
    const String                 source   = "module " + mod_name + ";\n" + generate_pass_shim(pass, info);

    CompileDescriptor desc{};
    desc.module = mod_name.c_str();
    desc.path   = mod_path.c_str();
    desc.source = source.c_str();
    return compiler.compile(desc);
}

Vector<uint8_t> MaterialShaderCompiler::pack_params(
    const MaterialAsset&       material,
    const MaterialShaderAsset& shader)
{
    const uint      buf_size = (shader.params_size + 15u) & ~15u;
    Vector<uint8_t> out(buf_size, 0u);
    if (buf_size == 0) {
        return out;
    }

    auto write_bytes = [&](uint offset, const void* src, usize bytes) {
        if (offset + bytes <= out.size()) {
            std::memcpy(out.data() + offset, src, bytes);
        }
    };

    for (const auto& field : shader.params) {
        auto it = material.params.find(field.name);
        if (it == material.params.end()) {
            // Fallback to transitional PBR fields when present on standard built-ins
            if (field.name == "base_color" && field.type == ShaderParamType::FLOAT4) {
                write_bytes(field.offset, &material.base_color_factor, sizeof(Vector4));
            } else if (field.name == "emissive" && field.type == ShaderParamType::FLOAT3) {
                write_bytes(field.offset, &material.emissive_factor, sizeof(Vector3));
            } else if (field.name == "metallic" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.metallic_factor, sizeof(float));
            } else if (field.name == "roughness" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.roughness_factor, sizeof(float));
            } else if (field.name == "clear_coat" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.clear_coat_factor, sizeof(float));
            } else if (field.name == "clear_coat_roughness" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.clear_coat_roughness, sizeof(float));
            } else if (field.name == "occlusion" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.occlusion_strength, sizeof(float));
            } else if (field.name == "alpha_cutoff" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.alpha_cutoff, sizeof(float));
            } else if (field.name == "normal_scale" && field.type == ShaderParamType::FLOAT) {
                write_bytes(field.offset, &material.normal_scale, sizeof(float));
            }
            continue;
        }

        const auto& val = it->second;
        switch (field.type) {
            case ShaderParamType::BOOL:
                if (const auto* b = std::get_if<bool>(&val)) {
                    uint u = *b ? 1u : 0u;
                    write_bytes(field.offset, &u, sizeof(uint));
                }
                break;
            case ShaderParamType::INT:
                if (const auto* v = std::get_if<int>(&val)) write_bytes(field.offset, v, sizeof(int));
                break;
            case ShaderParamType::UINT:
                if (const auto* v = std::get_if<uint>(&val)) write_bytes(field.offset, v, sizeof(uint));
                break;
            case ShaderParamType::FLOAT:
                if (const auto* v = std::get_if<float>(&val)) write_bytes(field.offset, v, sizeof(float));
                break;
            case ShaderParamType::FLOAT2:
                if (const auto* v = std::get_if<Vector2>(&val)) write_bytes(field.offset, v, sizeof(Vector2));
                break;
            case ShaderParamType::FLOAT3:
                if (const auto* v = std::get_if<Vector3>(&val)) write_bytes(field.offset, v, sizeof(Vector3));
                break;
            case ShaderParamType::FLOAT4:
                if (const auto* v = std::get_if<Vector4>(&val)) write_bytes(field.offset, v, sizeof(Vector4));
                break;
            case ShaderParamType::MAT4:
                if (const auto* v = std::get_if<Matrix4x4>(&val)) write_bytes(field.offset, v, sizeof(Matrix4x4));
                break;
            default:
                break;
        }
    }

    return out;
}

auto MaterialShaderCompiler::pack_material_params(
    ShadingModelID        model_id,
    const MaterialParams& mp,
    Vector<uint8_t>&      out_buffer) -> uint
{
    // Align start offset to 16 bytes for ByteAddressBuffer.Load<TMat.Params>
    const uint offset = static_cast<uint>((out_buffer.size() + 15u) & ~15u);
    out_buffer.resize(offset, 0);

    auto append_pod = [&](const auto& pod) {
        const size_t sz = sizeof(pod);
        out_buffer.resize(offset + ((sz + 15u) & ~15u), 0);
        std::memcpy(out_buffer.data() + offset, &pod, sz);
    };

    if (model_id == BuiltinShadingModels::CLEARCOAT) {
        struct alignas(16) GPUClearcoatParams
        {
            Vector4 base_color;
            Vector3 emissive;
            float   metallic;
            float   roughness;
            float   clear_coat;
            float   clear_coat_roughness;
            float   occlusion;
            float   alpha_cutoff;
            float   normal_scale;
        };
        GPUClearcoatParams p{};
        p.base_color           = mp.base_color;
        p.emissive             = Vector3(mp.emissive.x, mp.emissive.y, mp.emissive.z);
        p.metallic             = mp.metallic;
        p.roughness            = mp.roughness;
        p.clear_coat           = mp.clear_coat;
        p.clear_coat_roughness = mp.clear_coat_roughness > 0.0f ? mp.clear_coat_roughness : 0.04f;
        p.occlusion            = 1.0f;
        p.alpha_cutoff         = mp.alpha_cutoff;
        p.normal_scale         = 1.0f;
        append_pod(p);
    } else if (model_id == BuiltinShadingModels::SUBSURFACE) {
        struct alignas(16) GPUSubsurfaceParams
        {
            Vector4 base_color;
            Vector3 subsurface_color;
            float   roughness;
            float   subsurface_radius;
            float   occlusion;
            float   alpha_cutoff;
            float   pad0;
        };
        GPUSubsurfaceParams p{};
        p.base_color        = mp.base_color;
        p.subsurface_color  = Vector3(mp.custom_data.x, mp.custom_data.y, mp.custom_data.z);
        p.roughness         = mp.roughness;
        p.subsurface_radius = mp.custom_data.w;
        p.occlusion         = 1.0f;
        p.alpha_cutoff      = mp.alpha_cutoff;
        p.pad0              = 0.0f;
        append_pod(p);
    } else if (model_id == BuiltinShadingModels::UNLIT) {
        struct alignas(16) GPUUnlitParams
        {
            Vector4 base_color;
            float   alpha_cutoff;
            Vector3 pad0;
        };
        GPUUnlitParams p{};
        p.base_color   = mp.base_color;
        p.alpha_cutoff = mp.alpha_cutoff;
        p.pad0         = Vector3(0.0f);
        append_pod(p);
    } else {
        struct alignas(16) GPUStandardParams
        {
            Vector4 base_color;
            Vector3 emissive;
            float   metallic;
            float   roughness;
            float   occlusion;
            float   alpha_cutoff;
            float   normal_scale;
        };
        GPUStandardParams p{};
        p.base_color   = mp.base_color;
        p.emissive     = Vector3(mp.emissive.x, mp.emissive.y, mp.emissive.z);
        p.metallic     = mp.metallic;
        p.roughness    = mp.roughness;
        p.occlusion    = 1.0f;
        p.alpha_cutoff = mp.alpha_cutoff;
        p.normal_scale = 1.0f;
        append_pod(p);
    }

    return offset;
}
