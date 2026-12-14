#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Utilities/Math.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Graphics/RHIEnums.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Assets/Format/TextureAsset.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

// macro collision with Windows GDI
#undef OPAQUE

namespace lyra
{

    /**
     * @brief Dynamic typed parameter value stored on a MaterialAsset instance.
     */
    using MaterialParamValue = Variant<bool, int, uint, float, Vector2, Vector3, Vector4, Matrix4x4>;

    /**
     * @brief A material asset defining the visual appearance of a mesh surface.
     *
     * Serialized as a USDA file (.material) referencing a MaterialShaderAsset via `info:id`
     * (with seamless backward compatibility for legacy UsdPreviewSurface files).
     * All USD I/O is confined to the implementation (.cpp) files.
     */
    struct MaterialAsset
    {
        static constexpr CString name = "MaterialAsset";

        static constexpr AssetTypeID type = make_uuid("e3473e70-0002-4b21-8891-2719a9c8f002");

        static auto saver() -> AssetSaverAPI;
        static auto loader() -> AssetLoaderAPI;

        // Material shader reference (human-readable info:id + resolved AMS handle)
        String                    shader_id = "lyra:Standard";
        MaterialShaderAssetHandle matshader = {};

        // Generic shader-agnostic parameter & texture overrides (PBR, NPR, Displacement, etc.)
        HashMap<String, MaterialParamValue> params   = {};
        HashMap<String, TextureAssetHandle> textures = {};

        // Resolved shading model ID (mirrors matshader.guid / ShadingModelRegistry::resolve_id(shader_id))
        ShadingModelID shading_model_id   = BuiltinShadingModels::STANDARD;
        String         custom_shader_path = ""; // optional VFS path (e.g. sys:// or app://) for custom shaders

        // Transitional PBR parameters (mirrored to/from params during renderer migration)
        Vector4 base_color_factor    = Vector4(1.0f);
        Vector3 emissive_factor      = Vector3(0.0f);
        float   metallic_factor      = 0.0f;
        float   roughness_factor     = 1.0f;
        float   clear_coat_factor    = 0.0f;
        float   clear_coat_roughness = 0.04f;
        Vector4 custom_data          = Vector4(0.0f);
        float   alpha_cutoff         = 0.5f;
        float   occlusion_strength   = 1.0f;
        float   normal_scale         = 1.0f;

        // texture maps
        TextureAssetHandle albedo_map;
        TextureAssetHandle normal_map;
        TextureAssetHandle metallic_roughness_map;
        TextureAssetHandle emissive_map;
        TextureAssetHandle occlusion_map;

        // pipeline state
        MaterialBlendMode blend_mode  = MaterialBlendMode::OPAQUE;
        GPUCullMode       cull_mode   = GPUCullMode::BACK;
        bool              depth_write = true;
        bool              depth_test  = true;

        void set(StringView key, const MaterialParamValue& value)
        {
            params[String(key)] = value;
        }

        void set_texture(StringView key, TextureAssetHandle handle)
        {
            textures[String(key)] = handle;
        }

        template <typename T>
        T get(StringView key, const T& fallback = {}) const
        {
            auto it = params.find(String(key));
            if (it != params.end()) {
                if (const auto* val = std::get_if<T>(&it->second)) {
                    return *val;
                }
            }
            return fallback;
        }

        TextureAssetHandle get_texture(StringView key) const
        {
            auto it = textures.find(String(key));
            return it != textures.end() ? it->second : TextureAssetHandle{};
        }
    };

    using MaterialAssetHandle = AssetHandle<MaterialAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H
