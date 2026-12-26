#include <fstream>

// library headers
#include <Lyra/Assets.hpp>
#include <Lyra/Compiler.hpp>
#include <Lyra/Rendering.hpp>
#include <Lyra/Utilities.hpp>
#include <Lyra/FileSystem.hpp>

// third-party
// tinyusdz — only in .cpp, never in public headers
#include <tinyusdz.hh>
#include <usda-reader.hh>
#include <stream-reader.hh>

using namespace lyra;

static Logger get_logger()
{
    static Logger logger = create_logger("MaterialShader", LogLevel::trace);
    return logger;
}

static MaterialShaderCookerDescriptor g_cooker_config{};

static bool is_valid_identifier(StringView s)
{
    if (s.empty()) return false;
    unsigned char first = static_cast<unsigned char>(s[0]);
    if (!std::isalpha(first) && first != '_') return false;
    for (char c : s) {
        unsigned char uc = static_cast<unsigned char>(c);
        if (!std::isalnum(uc) && uc != '_') return false;
    }
    return true;
}

static bool is_valid_namespaced_id(StringView id)
{
    auto colon = id.find(':');
    if (colon == StringView::npos || colon == 0 || colon + 1 >= id.size()) {
        return false;
    }
    if (id.find(':', colon + 1) != StringView::npos) {
        return false;
    }
    return is_valid_identifier(id.substr(0, colon)) && is_valid_identifier(id.substr(colon + 1));
}

static String param_type_to_string(ShaderParamType t)
{
    switch (t) {
        case ShaderParamType::BOOL:
            return "bool";
        case ShaderParamType::INT:
            return "int";
        case ShaderParamType::UINT:
            return "uint";
        case ShaderParamType::FLOAT:
            return "float";
        case ShaderParamType::FLOAT2:
            return "float2";
        case ShaderParamType::FLOAT3:
            return "float3";
        case ShaderParamType::FLOAT4:
            return "float4";
        case ShaderParamType::INT2:
            return "int2";
        case ShaderParamType::INT3:
            return "int3";
        case ShaderParamType::INT4:
            return "int4";
        case ShaderParamType::UINT2:
            return "uint2";
        case ShaderParamType::UINT3:
            return "uint3";
        case ShaderParamType::UINT4:
            return "uint4";
        case ShaderParamType::MAT3:
            return "mat3";
        case ShaderParamType::MAT4:
            return "mat4";
        case ShaderParamType::TEXTURE_2D:
            return "texture2d";
        case ShaderParamType::TEXTURE_CUBE:
            return "textureCube";
        default:
            return "unknown";
    }
}

static String vfs_path_to_slang_module_name(StringView vfs_path)
{
    String s(vfs_path);
    auto   scheme = s.find("://");
    if (scheme != String::npos) {
        s = s.substr(scheme + 3);
    }
    if (s.starts_with("Shaders/")) {
        s = s.substr(8);
    }
    if (s.ends_with(".slang")) {
        s = s.substr(0, s.size() - 6);
    }
    for (char& c : s) {
        if (c == '/' || c == '\\') c = '.';
    }
    return s;
}

static bool extract_string_or_token(const tinyusdz::Attribute& attr, String& out)
{
    if (attr.get_value(&out)) {
        return true;
    }
    tinyusdz::value::token tok;
    if (attr.get_value(&tok)) {
        out = tok.str();
        return true;
    }
    return false;
}

MaterialValidationResult MaterialShaderAsset::validate_source(
    StringView                       usda_source,
    StringView                       source_name,
    const MaterialValidationOptions& options,
    MaterialShaderAsset*             out_parsed)
{
    MaterialValidationResult result{};
    const String             file_label(source_name);

    auto add_diag = [&](MaterialValidationSeverity sev, CString code, String msg, uint line = 0) {
        result.diagnostics.push_back(MaterialValidationDiagnostic{
            .severity = sev,
            .code     = code,
            .file     = file_label,
            .line     = line,
            .message  = std::move(msg),
        });
    };

    if (usda_source.empty()) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH001", "Empty .matshader source.");
        return result;
    }

    tinyusdz::StreamReader sr(
        reinterpret_cast<const uint8_t*>(usda_source.data()),
        usda_source.size(),
        /* swap_endian = */ false);

    tinyusdz::usda::USDAReader reader(&sr);
    if (!reader.read() || !reader.reconstruct_stage()) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH002", "Failed to parse .matshader USDA: " + reader.get_error());
        return result;
    }

    const tinyusdz::Stage& stage = reader.get_stage();

    const tinyusdz::Model* mat_prim = nullptr;
    for (const auto& root : stage.root_prims()) {
        if (root.prim_type_name() == "MaterialShader") {
            mat_prim = root.as<tinyusdz::Model>();
            if (mat_prim) break;
        }
    }

    if (!mat_prim) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH003", "Missing root `def MaterialShader` prim.");
        return result;
    }

    MaterialShaderAsset parsed{};
    parsed.shader_id.clear();
    parsed.shader_name = mat_prim->name;

    bool has_info_id       = false;
    bool has_shader_module = false;
    bool has_shader_type   = false;

    for (const auto& [prop_name, prop] : mat_prim->props) {
        if (!prop.is_attribute()) continue;
        const auto& attr = prop.get_attribute();

        if (prop_name == "info:id") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH004", "`info:id` must be a token or string.");
            } else {
                parsed.shader_id = s;
                has_info_id      = true;
            }
        } else if (prop_name == "lyra:shaderModule") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH005", "`lyra:shaderModule` must be a string.");
            } else {
                parsed.shader_module = s;
                has_shader_module    = true;
            }
        } else if (prop_name == "lyra:shaderType") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH006", "`lyra:shaderType` must be a string.");
            } else {
                parsed.shader_type = s;
                has_shader_type    = true;
            }
        } else if (prop_name == "lyra:domain") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH007", "`lyra:domain` must be a string.");
            } else {
                auto dom = parse_enum<MaterialDomain>(s);
                if (!dom) {
                    add_diag(MaterialValidationSeverity::ERROR, "MSH008", "Invalid `lyra:domain` value '" + s + "' (expected surface, decal, volume, or postprocess).");
                } else {
                    parsed.domain = *dom;
                }
            }
        } else if (prop_name == "lyra:blendMode") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH009", "`lyra:blendMode` must be a string.");
            } else {
                auto bm = parse_enum<MaterialBlendMode>(s);
                if (!bm) {
                    add_diag(MaterialValidationSeverity::ERROR, "MSH010", "Invalid `lyra:blendMode` value '" + s + "' (expected opaque, mask, or blend).");
                } else {
                    parsed.blend_mode = *bm;
                }
            }
        } else if (prop_name == "lyra:cullMode") {
            String s;
            if (!extract_string_or_token(attr, s)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH011", "`lyra:cullMode` must be a string.");
            } else {
                auto cm = parse_enum<GPUCullMode>(s);
                if (!cm) {
                    add_diag(MaterialValidationSeverity::ERROR, "MSH012", "Invalid `lyra:cullMode` value '" + s + "' (expected none, front, or back).");
                } else {
                    parsed.cull_mode = *cm;
                }
            }
        } else if (prop_name == "lyra:depthWrite") {
            bool b = true;
            if (!attr.get_value(&b)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH013", "`lyra:depthWrite` must be a bool.");
            } else {
                parsed.depth_write = b;
            }
        } else if (prop_name == "lyra:depthTest") {
            bool b = true;
            if (!attr.get_value(&b)) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH014", "`lyra:depthTest` must be a bool.");
            } else {
                parsed.depth_test = b;
            }
        } else if (prop_name.starts_with("lyra:")) {
            add_diag(MaterialValidationSeverity::WARNING, "MSH090", "Unknown attribute '" + prop_name + "' on MaterialShader prim.");
        }
    }

    // Required field checks
    if (!has_info_id || parsed.shader_id.empty()) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH015", "Missing required attribute `info:id`.");
    } else if (!is_valid_namespaced_id(parsed.shader_id)) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH016", "Invalid `info:id` '" + parsed.shader_id + "': expected `<namespace>:<name>` (e.g. 'lyra:Clearcoat').");
    } else if (options.existing_ids && options.existing_ids->contains(parsed.shader_id)) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH017", "Duplicate `info:id` '" + parsed.shader_id + "' already registered.");
    }

    if (!has_shader_module || parsed.shader_module.empty()) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH018", "Missing required attribute `lyra:shaderModule`.");
    } else if (!VFSPath::has_protocol(parsed.shader_module)) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH019", "`lyra:shaderModule` must use a VFS scheme (e.g. 'sys://...' or 'app://...'), got '" + parsed.shader_module + "'.");
    } else if (options.fs_loader) {
        auto content = options.fs_loader->read<char>(parsed.shader_module.c_str());
        if (!content || content->empty()) {
            add_diag(MaterialValidationSeverity::ERROR, "MSH020", "Could not resolve `lyra:shaderModule` '" + parsed.shader_module + "' via FileLoader.");
        }
    }

    if (!has_shader_type || parsed.shader_type.empty()) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH021", "Missing required attribute `lyra:shaderType`.");
    } else if (!is_valid_identifier(parsed.shader_type)) {
        add_diag(MaterialValidationSeverity::ERROR, "MSH022", "Invalid `lyra:shaderType` identifier '" + parsed.shader_type + "'.");
    }

    // Render-state sanity warnings
    if (parsed.blend_mode == MaterialBlendMode::BLEND && parsed.depth_write) {
        add_diag(MaterialValidationSeverity::WARNING, "MSH091", "Translucent material (`lyra:blendMode = \"blend\"`) has `lyra:depthWrite = true`; this usually causes sorting artifacts.");
    }

    // Stage 2: Slang contract & Params reflection validation (when Compiler is provided)
    if (result.ok() && options.compiler && options.compiler->handle.valid()) {
        auto mod_res = options.compiler->compile(Path(parsed.shader_module));
        if (!mod_res) {
            add_diag(MaterialValidationSeverity::ERROR, "MSH101", "Failed to compile Slang module '" + parsed.shader_module + "': " + mod_res.error());
        } else {
            static std::atomic<ulong> s_probe_counter{0};
            const String              probe_mod_name = "_lyra_mat_probe_" + std::to_string(++s_probe_counter);
            const String              probe_mod_path = probe_mod_name + ".slang";
            const String              import_name    = vfs_path_to_slang_module_name(parsed.shader_module);
            const String&             type_str       = parsed.shader_type;

            String probe_src;
            probe_src += "module " + probe_mod_name + ";\n";
            probe_src += "import lyra;\n";
            probe_src += "import Common.MaterialShader;\n";
            probe_src += "import " + import_name + ";\n\n";
            probe_src += "[[lyra::binding(0, 0)]]\n";
            probe_src += "public StructuredBuffer<" + type_str + ".Params> _lyra_params_probe;\n";
            probe_src += "[[lyra::binding(1, 0)]]\n";
            probe_src += "public RWStructuredBuffer<float4> _lyra_probe_out;\n\n";
            probe_src += "float4 _lyra_eval_contract<TMat : IMaterialShader>(TMat.Params p)\n";
            probe_src += "{\n";
            probe_src += "    VertexAttributes v;\n";
            probe_src += "    v.position = float3(0.0); v.normal = float3(0.0, 1.0, 0.0); v.tangent = float4(1.0, 0.0, 0.0, 1.0); v.uv = float2(0.0);\n";
            probe_src += "    GeometryContext ctx;\n";
            probe_src += "    ctx.model = float4x4(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1); ctx.time = 0.0; ctx.prev_time = 0.0; ctx.delta_time = 0.0; ctx.instance_id = 0u; ctx.vertex_id = 0u;\n";
            probe_src += "    TMat.deform_vertex(v, ctx, p);\n";
            probe_src += "    SurfaceInput si;\n";
            probe_src += "    si.world_pos = v.position; si.normal = v.normal; si.tangent = v.tangent; si.uv = v.uv; si.duv_dx = float2(0.0); si.duv_dy = float2(0.0); si.mip_lod = 0.0; si.use_explicit_lod = 1u; si.view_dir = float3(0.0, 0.0, 1.0); si.material_id = 0u; si.time = 0.0; si.prev_time = 0.0; si.delta_time = 0.0;\n";
            probe_src += "    var surf = TMat.evaluate_surface(si, p);\n";
            probe_src += "    LightSample ls;\n";
            probe_src += "    ls.direction = float3(0.0, 1.0, 0.0); ls.radiance = float3(1.0); ls.shadow = 1.0;\n";
            probe_src += "    float3 direct = TMat.evaluate_direct(surf, p, si.view_dir, ls);\n";
            probe_src += "    uint rng = 1u;\n";
            probe_src += "    BSDFSample bs = TMat.sample_bsdf(surf, p, si.view_dir, rng);\n";
            probe_src += "    return float4(direct + bs.weight + surf.get_emissive() + surf.get_albedo_hint() + surf.get_world_normal(), surf.get_opacity() + surf.get_alpha_cutoff());\n";
            probe_src += "}\n\n";
            probe_src += "[shader(\"compute\")]\n";
            probe_src += "[numthreads(1, 1, 1)]\n";
            probe_src += "public void _lyra_validate_contract()\n";
            probe_src += "{\n";
            probe_src += "    _lyra_probe_out[0] = _lyra_eval_contract<" + type_str + ">(_lyra_params_probe[0]);\n";
            probe_src += "}\n";

            CompileDescriptor pdesc{};
            pdesc.module = probe_mod_name.c_str();
            pdesc.path   = probe_mod_path.c_str();
            pdesc.source = probe_src.c_str();

            auto probe_mod = options.compiler->compile(pdesc);
            if (!probe_mod) {
                add_diag(MaterialValidationSeverity::ERROR, "MSH102", "Slang IMaterialShader validation failed for '" + type_str + "': " + probe_mod.error());
            } else {
                auto refl_res = options.compiler->reflect({ShaderEntryPoint(*probe_mod.value(), "_lyra_validate_contract")});
                if (!refl_res) {
                    add_diag(MaterialValidationSeverity::ERROR, "MSH102", "Failed to reflect IMaterialShader contract for '" + type_str + "': " + refl_res.error());
                } else {
                    auto layout_res = refl_res.value()->get_struct_layout("_lyra_params_probe");
                    if (!layout_res) {
                        add_diag(MaterialValidationSeverity::ERROR, "MSH102", "Failed to reflect Params struct for '" + type_str + "': " + layout_res.error());
                    } else {
                        const auto& layout = layout_res.value();
                        parsed.params_size = layout.size;
                        parsed.params      = layout.fields;

                        constexpr uint MAX_PARAMS_BYTES = 4096;
                        if (parsed.params_size > MAX_PARAMS_BYTES) {
                            add_diag(MaterialValidationSeverity::ERROR, "MSH103", "Reflected Params size (" + std::to_string(parsed.params_size) + " bytes) exceeds maximum budget (" + std::to_string(MAX_PARAMS_BYTES) + " bytes).");
                        }

                        for (const auto& f : parsed.params) {
                            if (f.type == ShaderParamType::UNKNOWN) {
                                add_diag(MaterialValidationSeverity::ERROR, "MSH104", "Unsupported parameter field type on '" + f.name + "' in " + parsed.shader_type + ".Params.");
                            }
                            if (f.has_range && f.range_min > f.range_max) {
                                add_diag(MaterialValidationSeverity::ERROR, "MSH105", "Invalid [[lyra::range]] on '" + f.name + "': min (" + std::to_string(f.range_min) + ") > max (" + std::to_string(f.range_max) + ").");
                            }
                        }
                    }
                }
            }
        }
    }

    if (out_parsed && result.ok()) {
        *out_parsed = std::move(parsed);
    }

    return result;
}

MaterialValidationResult MaterialShaderAsset::validate_file(
    const Path&                      file_path,
    const MaterialValidationOptions& options,
    MaterialShaderAsset*             out_parsed)
{
    const String path_str = file_path.generic_string();
    String       source;

    if (VFSPath::has_protocol(path_str)) {
        if (!options.fs_loader) {
            MaterialValidationResult res{};
            res.diagnostics.push_back(MaterialValidationDiagnostic{
                .severity = MaterialValidationSeverity::ERROR,
                .code     = "MSH000",
                .file     = path_str,
                .line     = 0,
                .message  = "FileLoader required to validate VFS path '" + path_str + "'.",
            });
            return res;
        }
        auto data = options.fs_loader->read<char>(path_str.c_str());
        if (!data || data->empty()) {
            MaterialValidationResult res{};
            res.diagnostics.push_back(MaterialValidationDiagnostic{
                .severity = MaterialValidationSeverity::ERROR,
                .code     = "MSH001",
                .file     = path_str,
                .line     = 0,
                .message  = "Failed to read .matshader from VFS: '" + path_str + "'.",
            });
            return res;
        }
        usize len = data->size();
        if (len > 0 && data->back() == '\0') --len;
        source.assign(data->data(), len);
    } else {
        std::ifstream f(file_path, std::ios::binary);
        if (!f.is_open()) {
            MaterialValidationResult res{};
            res.diagnostics.push_back(MaterialValidationDiagnostic{
                .severity = MaterialValidationSeverity::ERROR,
                .code     = "MSH001",
                .file     = path_str,
                .line     = 0,
                .message  = "Failed to open .matshader file: '" + path_str + "'.",
            });
            return res;
        }
        std::ostringstream ss;
        ss << f.rdbuf();
        source = ss.str();
    }

    return validate_source(source, path_str, options, out_parsed);
}

static void* load_matshader_asset(FileLoader* loader, FSPath path)
{
    if (!loader || !path) return nullptr;

    auto content = loader->read<char>(path);
    if (!content || content->empty()) {
        get_logger()->error("Failed to read .matshader file: {}", path);
        return nullptr;
    }

    usize len = content->size();
    if (len > 0 && content->back() == '\0') --len;

    MaterialShaderAsset       parsed{};
    MaterialValidationOptions opts{};
    opts.fs_loader = loader;

    auto validation = MaterialShaderAsset::validate_source(StringView(content->data(), len), path, opts, &parsed);
    for (const auto& d : validation.diagnostics) {
        if (d.severity == MaterialValidationSeverity::ERROR) {
            get_logger()->error("[{}] {}: {}", d.code, d.file, d.message);
        } else {
            get_logger()->warn("[{}] {}: {}", d.code, d.file, d.message);
        }
    }

    if (!validation.ok()) {
        return nullptr;
    }

    if (!parsed.shader_id.empty() && !ShadingModelRegistry::resolve_id(parsed.shader_id)) {
        ShadingModelRegistry::register_matshader(
            ShadingModelRegistry::id_from_shader_id(parsed.shader_id),
            parsed);
    }

    return new MaterialShaderAsset(std::move(parsed));
}

static void unload_matshader_asset(void* asset)
{
    delete reinterpret_cast<MaterialShaderAsset*>(asset);
}

static uint get_matshader_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".matshader";
    }
    return 1;
}

static bool save_matshader_asset(const void* raw_asset, OSPath path)
{
    auto asset = reinterpret_cast<const MaterialShaderAsset*>(raw_asset);
    if (!asset || !path) return false;

    std::ofstream file(path);
    if (!file.is_open()) return false;

    const String prim_name = asset->shader_name.empty() ? String("MaterialShader") : asset->shader_name;

    file << "#usda 1.0\n"
         << "(\n"
         << "    defaultPrim = \"" << prim_name << "\"\n"
         << ")\n\n"
         << "def MaterialShader \"" << prim_name << "\"\n"
         << "{\n"
         << "    uniform token  info:id           = \"" << asset->shader_id << "\"\n"
         << "    uniform string lyra:shaderModule = \"" << asset->shader_module << "\"\n"
         << "    uniform string lyra:shaderType   = \"" << asset->shader_type << "\"\n"
         << "    uniform string lyra:domain       = \"" << to_lower(to_string(asset->domain)) << "\"\n"
         << "    uniform string lyra:blendMode    = \"" << to_lower(to_string(asset->blend_mode)) << "\"\n"
         << "    uniform string lyra:cullMode     = \"" << to_lower(to_string(asset->cull_mode)) << "\"\n"
         << "    uniform bool   lyra:depthWrite   = " << (asset->depth_write ? "true" : "false") << "\n"
         << "    uniform bool   lyra:depthTest    = " << (asset->depth_test ? "true" : "false") << "\n"
         << "}\n";

    file.close();
    return !file.fail();
}

static void configure_matshader_cooker(const AssetConfigContext& context)
{
    if (context.desc_data && context.desc_type == MaterialShaderCookerDescriptor::type && context.desc_size == sizeof(MaterialShaderCookerDescriptor)) {
        g_cooker_config = *reinterpret_cast<const MaterialShaderCookerDescriptor*>(context.desc_data);
    }
}

static bool process_matshader(JSON& metadata, OSPath source_path, OSPath caches_root)
{
    if (!source_path || !caches_root) {
        get_logger()->error("process_matshader: null source_path or caches_root.");
        return false;
    }

    if (!metadata.contains("guid") || !metadata["guid"].is_number()) {
        get_logger()->error("process_matshader: metadata missing valid 'guid'.");
        return false;
    }

    MaterialValidationOptions opts{};
    opts.fs_loader = g_cooker_config.fs_loader;
    if (g_cooker_config.compiler.handle.valid()) {
        opts.compiler = &g_cooker_config.compiler;
    }

    MaterialShaderAsset parsed{};
    auto                validation = MaterialShaderAsset::validate_file(Path(source_path), opts, &parsed);
    for (const auto& d : validation.diagnostics) {
        if (d.severity == MaterialValidationSeverity::ERROR) {
            get_logger()->error("[{}] {}: {}", d.code, d.file, d.message);
        } else {
            get_logger()->warn("[{}] {}: {}", d.code, d.file, d.message);
        }
    }

    if (!validation.ok()) {
        return false;
    }

    const AssetID   guid      = metadata["guid"].get<AssetID>();
    const Path      cache_dir = Path(caches_root) / "shading";
    std::error_code ec;
    fs::create_directories(cache_dir, ec);

    const Path dst = cache_dir / (std::to_string(guid) + ".matshader");
    if (!save_matshader_asset(&parsed, dst.c_str())) {
        get_logger()->error("process_matshader: failed to write cooked .matshader to {}", dst.string());
        return false;
    }

    metadata["path"]          = fs::relative(dst, Path(caches_root)).generic_string();
    metadata["shader_id"]     = parsed.shader_id;
    metadata["shader_name"]   = parsed.shader_name;
    metadata["shader_module"] = parsed.shader_module;
    metadata["shader_type"]   = parsed.shader_type;
    metadata["params_size"]   = parsed.params_size;

    JSON params_json = JSON::array();
    for (const auto& f : parsed.params) {
        JSON entry      = JSON::object();
        entry["name"]   = f.name;
        entry["type"]   = param_type_to_string(f.type);
        entry["offset"] = f.offset;
        entry["size"]   = f.size;
        if (f.has_range) {
            entry["range"] = JSON::array({f.range_min, f.range_max});
        }
        params_json.push_back(std::move(entry));
    }
    metadata["params"] = std::move(params_json);

    return true;
}

namespace lyra::matshader::loader
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_MATSHADER_VERBOSITY"));
    }

    void cleanup()
    {
    }

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.configure                = nullptr;
        api.load                     = load_matshader_asset;
        api.unload                   = unload_matshader_asset;
        api.get_supported_extensions = get_matshader_extensions;
        return api;
    }
} // namespace lyra::matshader::loader

namespace lyra::matshader::saver
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetSaverAPI create()
    {
        auto api                     = AssetSaverAPI{};
        api.configure                = nullptr;
        api.save                     = save_matshader_asset;
        api.get_supported_extensions = get_matshader_extensions;
        return api;
    }
} // namespace lyra::matshader::saver

namespace lyra::matshader::cooker
{
    void prepare()
    {
    }

    void cleanup()
    {
    }

    AssetCookerAPI create()
    {
        auto api                     = AssetCookerAPI{};
        api.configure                = configure_matshader_cooker;
        api.process                  = process_matshader;
        api.get_supported_extensions = get_matshader_extensions;
        return api;
    }
} // namespace lyra::matshader::cooker
