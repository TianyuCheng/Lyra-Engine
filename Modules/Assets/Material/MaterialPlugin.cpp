#include <fstream>

// library headers
#include <Lyra/Assets.hpp>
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
    static Logger logger = create_logger("Material", LogLevel::trace);
    return logger;
}

static bool extract_generic_param(const tinyusdz::Attribute& attr, MaterialParamValue& out)
{
    bool b = false;
    if (attr.get_value(&b)) {
        out = b;
        return true;
    }
    int i = 0;
    if (attr.get_value(&i)) {
        out = i;
        return true;
    }
    uint u = 0;
    if (attr.get_value(&u)) {
        out = u;
        return true;
    }
    float f = 0.0f;
    if (attr.get_value(&f)) {
        out = f;
        return true;
    }
    tinyusdz::value::float2 v2;
    if (attr.get_value(&v2)) {
        out = Vector2(v2[0], v2[1]);
        return true;
    }
    tinyusdz::value::float3 v3;
    if (attr.get_value(&v3)) {
        out = Vector3(v3[0], v3[1], v3[2]);
        return true;
    }
    tinyusdz::value::color3f c3;
    if (attr.get_value(&c3)) {
        out = Vector3(c3[0], c3[1], c3[2]);
        return true;
    }
    tinyusdz::value::float4 v4;
    if (attr.get_value(&v4)) {
        out = Vector4(v4[0], v4[1], v4[2], v4[3]);
        return true;
    }
    tinyusdz::value::color4f c4;
    if (attr.get_value(&c4)) {
        out = Vector4(c4[0], c4[1], c4[2], c4[3]);
        return true;
    }
    return false;
}

static void* load_material_asset(FileLoader* loader, FSPath path)
{
    auto content = loader->read<char>(path);
    if (!content || content->empty()) {
        get_logger()->error("failed to read material file: {}", path);
        return nullptr;
    }

    tinyusdz::StreamReader sr(
        reinterpret_cast<const uint8_t*>(content->data()),
        content->size(),
        /* swap_endian = */ false);

    tinyusdz::usda::USDAReader reader(&sr);
    if (!reader.read() || !reader.reconstruct_stage()) {
        get_logger()->error("failed to parse .material USDA at {}: {}", path, reader.get_error());
        return nullptr;
    }

    const tinyusdz::Stage& stage = reader.get_stage();
    auto                   asset = new MaterialAsset();

    for (const auto& root : stage.root_prims()) {
        const tinyusdz::Material* mat = root.as<tinyusdz::Material>();
        if (!mat) continue;

        for (const auto& [prop_name, prop] : mat->props) {
            if (!prop.is_attribute()) continue;
            const auto& attr = prop.get_attribute();

            if (prop_name == "lyra:blendMode") {
                String s;
                if (attr.get_value(&s)) {
                    asset->blend_mode = parse_enum<MaterialBlendMode>(s).value_or(MaterialBlendMode::OPAQUE);
                }
            } else if (prop_name == "lyra:cullMode") {
                String s;
                if (attr.get_value(&s)) {
                    asset->cull_mode = parse_enum<GPUCullMode>(s).value_or(GPUCullMode::BACK);
                }
            } else if (prop_name == "lyra:depthWrite") {
                bool b = true;
                if (attr.get_value(&b)) asset->depth_write = b;
            } else if (prop_name == "lyra:depthTest") {
                bool b = true;
                if (attr.get_value(&b)) asset->depth_test = b;
            }
        }

        for (const auto& child : root.children()) {
            const tinyusdz::Shader* shader = child.as<tinyusdz::Shader>();
            if (!shader) continue;

            // Read info:id (aliasing legacy "UsdPreviewSurface" -> "lyra:Standard")
            if (!shader->info_id.empty()) {
                if (shader->info_id == "UsdPreviewSurface") {
                    asset->shader_id = "lyra:Standard";
                } else {
                    asset->shader_id = shader->info_id;
                }
                if (auto resolved = ShadingModelRegistry::resolve_id(asset->shader_id)) {
                    asset->shading_model_id = *resolved;
                    asset->matshader        = MaterialShaderAssetHandle(*resolved);
                }
            }

            auto process_props = [&](const std::map<String, tinyusdz::Property>& props) {
                for (const auto& [prop_name, prop] : props) {
                    if (!prop.is_attribute()) continue;
                    const auto& attr = prop.get_attribute();

                    if (prop_name == "info:id") {
                        String                 s;
                        tinyusdz::value::token tok;
                        if (attr.get_value(&s) || (attr.get_value(&tok) && (s = tok.str(), true))) {
                            asset->shader_id = (s == "UsdPreviewSurface") ? String("lyra:Standard") : s;
                            if (auto resolved = ShadingModelRegistry::resolve_id(asset->shader_id)) {
                                asset->shading_model_id = *resolved;
                                asset->matshader        = MaterialShaderAssetHandle(*resolved);
                            }
                        }
                        continue;
                    }

                    // Legacy UsdPreviewSurface + lyra:* PBR mappings
                    if (prop_name == "inputs:diffuseColor") {
                        tinyusdz::value::color3f col;
                        if (attr.get_value(&col)) {
                            asset->base_color_factor.x = col[0];
                            asset->base_color_factor.y = col[1];
                            asset->base_color_factor.z = col[2];
                            asset->set("base_color", asset->base_color_factor);
                        }
                    } else if (prop_name == "inputs:base_color") {
                        tinyusdz::value::color4f col;
                        tinyusdz::value::float4  v4;
                        if (attr.get_value(&col)) {
                            asset->base_color_factor = Vector4(col[0], col[1], col[2], col[3]);
                            asset->set("base_color", asset->base_color_factor);
                        } else if (attr.get_value(&v4)) {
                            asset->base_color_factor = Vector4(v4[0], v4[1], v4[2], v4[3]);
                            asset->set("base_color", asset->base_color_factor);
                        }
                    } else if (prop_name == "inputs:metallic") {
                        float f = 0.0f;
                        if (attr.get_value(&f)) {
                            asset->metallic_factor = f;
                            asset->set("metallic", f);
                        }
                    } else if (prop_name == "inputs:roughness") {
                        float f = 1.0f;
                        if (attr.get_value(&f)) {
                            asset->roughness_factor = f;
                            asset->set("roughness", f);
                        }
                    } else if (prop_name == "inputs:clear_coat") {
                        float f = 0.0f;
                        if (attr.get_value(&f)) {
                            asset->clear_coat_factor = f;
                            asset->set("clear_coat", f);
                        }
                    } else if (prop_name == "inputs:clear_coat_roughness") {
                        float f = 0.04f;
                        if (attr.get_value(&f)) {
                            asset->clear_coat_roughness = f;
                            asset->set("clear_coat_roughness", f);
                        }
                    } else if (prop_name == "inputs:emissiveColor" || prop_name == "inputs:emissive") {
                        tinyusdz::value::color3f col;
                        tinyusdz::value::float3  v3;
                        if (attr.get_value(&col)) {
                            asset->emissive_factor = Vector3(col[0], col[1], col[2]);
                            asset->set("emissive", asset->emissive_factor);
                        } else if (attr.get_value(&v3)) {
                            asset->emissive_factor = Vector3(v3[0], v3[1], v3[2]);
                            asset->set("emissive", asset->emissive_factor);
                        }
                    } else if (prop_name == "inputs:opacity") {
                        float f = 1.0f;
                        if (attr.get_value(&f)) {
                            asset->base_color_factor.w = f;
                            asset->set("base_color", asset->base_color_factor);
                        }
                    } else if (prop_name == "inputs:occlusion") {
                        float f = 1.0f;
                        if (attr.get_value(&f)) {
                            asset->occlusion_strength = f;
                            asset->set("occlusion", f);
                        }
                    } else if (prop_name == "lyra:albedoMap") {
                        String s;
                        if (attr.get_value(&s) && !s.empty()) {
                            try {
                                auto h            = TextureAssetHandle(std::stoull(s));
                                asset->albedo_map = h;
                                asset->set_texture("albedo_map", h);
                            } catch (...) {
                            }
                        }
                    } else if (prop_name == "lyra:normalMap") {
                        String s;
                        if (attr.get_value(&s) && !s.empty()) {
                            try {
                                auto h            = TextureAssetHandle(std::stoull(s));
                                asset->normal_map = h;
                                asset->set_texture("normal_map", h);
                            } catch (...) {
                            }
                        }
                    } else if (prop_name == "lyra:metallicRoughnessMap") {
                        String s;
                        if (attr.get_value(&s) && !s.empty()) {
                            try {
                                auto h                        = TextureAssetHandle(std::stoull(s));
                                asset->metallic_roughness_map = h;
                                asset->set_texture("metallic_roughness_map", h);
                            } catch (...) {
                            }
                        }
                    } else if (prop_name == "lyra:emissiveMap") {
                        String s;
                        if (attr.get_value(&s) && !s.empty()) {
                            try {
                                auto h              = TextureAssetHandle(std::stoull(s));
                                asset->emissive_map = h;
                                asset->set_texture("emissive_map", h);
                            } catch (...) {
                            }
                        }
                    } else if (prop_name == "lyra:occlusionMap") {
                        String s;
                        if (attr.get_value(&s) && !s.empty()) {
                            try {
                                auto h               = TextureAssetHandle(std::stoull(s));
                                asset->occlusion_map = h;
                                asset->set_texture("occlusion_map", h);
                            } catch (...) {
                            }
                        }
                    } else if (prop_name == "lyra:normalScale" || prop_name == "inputs:normal_scale") {
                        float f = 1.0f;
                        if (attr.get_value(&f)) {
                            asset->normal_scale = f;
                            asset->set("normal_scale", f);
                        }
                    } else if (prop_name == "lyra:alphaCutoff" || prop_name == "inputs:alpha_cutoff") {
                        float f = 0.5f;
                        if (attr.get_value(&f)) {
                            asset->alpha_cutoff = f;
                            asset->set("alpha_cutoff", f);
                        }
                    } else if (prop_name.starts_with("inputs:")) {
                        // Generic parameter or texture handle for any custom MaterialShader (NPR, Hair, Water, etc.)
                        const String key = prop_name.substr(7);
                        MaterialParamValue val;
                        if (extract_generic_param(attr, val)) {
                            asset->set(key, val);
                        } else {
                            String s;
                            if (attr.get_value(&s) && !s.empty()) {
                                try {
                                    asset->set_texture(key, TextureAssetHandle(std::stoull(s)));
                                } catch (...) {
                                }
                            }
                        }
                    }
                }
            };

            if (const auto* surface = shader->value.as<tinyusdz::UsdPreviewSurface>()) {
                tinyusdz::value::color3f col;
                if (surface->diffuseColor.get_value().get_scalar(&col)) {
                    asset->base_color_factor.x = col[0];
                    asset->base_color_factor.y = col[1];
                    asset->base_color_factor.z = col[2];
                }
                float f = 0.0f;
                if (surface->metallic.get_value().get_scalar(&f)) {
                    asset->metallic_factor = f;
                    asset->set("metallic", f);
                }
                if (surface->roughness.get_value().get_scalar(&f)) {
                    asset->roughness_factor = f;
                    asset->set("roughness", f);
                }
                if (surface->emissiveColor.get_value().get_scalar(&col)) {
                    asset->emissive_factor.x = col[0];
                    asset->emissive_factor.y = col[1];
                    asset->emissive_factor.z = col[2];
                    asset->set("emissive", asset->emissive_factor);
                }
                if (surface->opacity.get_value().get_scalar(&f)) {
                    asset->base_color_factor.w = f;
                }
                asset->set("base_color", asset->base_color_factor);
                if (surface->occlusion.get_value().get_scalar(&f)) {
                    asset->occlusion_strength = f;
                    asset->set("occlusion", f);
                }

                process_props(surface->props);
            }

            if (const auto* node = shader->value.as<tinyusdz::ShaderNode>()) {
                process_props(node->props);
            }

            process_props(shader->props);
        }
    }

    return asset;
}

static void unload_material_asset(void* asset)
{
    delete reinterpret_cast<MaterialAsset*>(asset);
}

static uint get_material_extensions(CString* extensions)
{
    if (extensions) {
        extensions[0] = ".material";
    }
    return 1;
}

static void write_generic_param(std::ofstream& file, const String& key, const MaterialParamValue& val)
{
    std::visit(
        [&](const auto& v) {
            using T = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<T, bool>) {
                file << "        bool inputs:" << key << " = " << (v ? "true" : "false") << "\n";
            } else if constexpr (std::is_same_v<T, int>) {
                file << "        int inputs:" << key << " = " << v << "\n";
            } else if constexpr (std::is_same_v<T, uint>) {
                file << "        uint inputs:" << key << " = " << v << "\n";
            } else if constexpr (std::is_same_v<T, float>) {
                file << "        float inputs:" << key << " = " << v << "\n";
            } else if constexpr (std::is_same_v<T, Vector2>) {
                file << "        float2 inputs:" << key << " = (" << v.x << ", " << v.y << ")\n";
            } else if constexpr (std::is_same_v<T, Vector3>) {
                file << "        float3 inputs:" << key << " = (" << v.x << ", " << v.y << ", " << v.z << ")\n";
            } else if constexpr (std::is_same_v<T, Vector4>) {
                file << "        float4 inputs:" << key << " = (" << v.x << ", " << v.y << ", " << v.z << ", " << v.w << ")\n";
            }
        },
        val);
}

static bool save_material_asset(const void* raw_asset, OSPath path)
{
    const auto* asset = reinterpret_cast<const MaterialAsset*>(raw_asset);
    if (!asset) return false;

    std::ofstream file(path);
    if (!file.is_open()) return false;

    const String effective_shader_id = asset->shader_id.empty() ? String("lyra:Standard") : asset->shader_id;

    file << "#usda 1.0\n"
         << "(\n"
         << "    defaultPrim = \"Material\"\n"
         << ")\n\n"
         << "def Material \"Material\"\n"
         << "{\n"
         << "    token outputs:surface.connect = </Material/SurfaceShader.outputs:surface>\n"
         << "    custom string lyra:blendMode = \"" << to_lower(to_string(asset->blend_mode)) << "\"\n"
         << "    custom string lyra:cullMode = \"" << to_lower(to_string(asset->cull_mode)) << "\"\n"
         << "    custom bool lyra:depthWrite = " << (asset->depth_write ? "true" : "false") << "\n"
         << "    custom bool lyra:depthTest = " << (asset->depth_test ? "true" : "false") << "\n\n"
         << "    def Shader \"SurfaceShader\"\n"
         << "    {\n"
         << "        uniform token info:id = \"" << effective_shader_id << "\"\n"
         << "        color3f inputs:diffuseColor = ("
         << asset->base_color_factor.x << ", " << asset->base_color_factor.y << ", " << asset->base_color_factor.z << ")\n"
         << "        float inputs:metallic = " << asset->metallic_factor << "\n"
         << "        float inputs:roughness = " << asset->roughness_factor << "\n"
         << "        color3f inputs:emissiveColor = ("
         << asset->emissive_factor.x << ", " << asset->emissive_factor.y << ", " << asset->emissive_factor.z << ")\n"
         << "        float inputs:opacity = " << asset->base_color_factor.w << "\n"
         << "        float inputs:occlusion = " << asset->occlusion_strength << "\n"
         << "        token outputs:surface\n\n";

    // Write any custom/generic parameters not already covered by standard PBR fields
    for (const auto& [key, val] : asset->params) {
        if (key == "base_color" || key == "metallic" || key == "roughness" ||
            key == "emissive" || key == "occlusion" || key == "normal_scale" || key == "alpha_cutoff") {
            continue;
        }
        write_generic_param(file, key, val);
    }

    if (asset->albedo_map.valid()) {
        file << "        custom string lyra:albedoMap = \"" << std::to_string(asset->albedo_map.guid) << "\"\n";
    }
    if (asset->normal_map.valid()) {
        file << "        custom string lyra:normalMap = \"" << std::to_string(asset->normal_map.guid) << "\"\n";
    }
    if (asset->metallic_roughness_map.valid()) {
        file << "        custom string lyra:metallicRoughnessMap = \"" << std::to_string(asset->metallic_roughness_map.guid) << "\"\n";
    }
    if (asset->emissive_map.valid()) {
        file << "        custom string lyra:emissiveMap = \"" << std::to_string(asset->emissive_map.guid) << "\"\n";
    }
    if (asset->occlusion_map.valid()) {
        file << "        custom string lyra:occlusionMap = \"" << std::to_string(asset->occlusion_map.guid) << "\"\n";
    }

    for (const auto& [key, handle] : asset->textures) {
        if (!handle.valid()) continue;
        if (key == "albedo_map" || key == "normal_map" || key == "metallic_roughness_map" ||
            key == "emissive_map" || key == "occlusion_map") {
            continue;
        }
        file << "        custom string inputs:" << key << " = \"" << std::to_string(handle.guid) << "\"\n";
    }

    file << "        custom float lyra:normalScale = " << asset->normal_scale << "\n"
         << "        custom float lyra:occlusionStrength = " << asset->occlusion_strength << "\n"
         << "        custom float lyra:alphaCutoff = " << asset->alpha_cutoff << "\n"
         << "    }\n"
         << "}\n";

    file.close();
    return !file.fail();
}

namespace lyra::material::loader
{
    void prepare()
    {
        get_logger()->set_level(parse_log_level_from_env("LYRA_MATERIAL_VERBOSITY"));
    }

    void cleanup()
    {
    }

    AssetLoaderAPI create()
    {
        auto api                     = AssetLoaderAPI{};
        api.configure                = nullptr;
        api.load                     = load_material_asset;
        api.unload                   = unload_material_asset;
        api.get_supported_extensions = get_material_extensions;
        return api;
    }
} // namespace lyra::material::loader

namespace lyra::material::saver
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
        api.save                     = save_material_asset;
        api.get_supported_extensions = get_material_extensions;
        return api;
    }
} // namespace lyra::material::saver
