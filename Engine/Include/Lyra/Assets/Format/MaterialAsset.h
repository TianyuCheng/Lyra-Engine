#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H

#include <Lyra/Utilities/Math.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>
#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Graphics/RHIEnums.h>
#include <Lyra/Assets/Format/TextureAsset.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

// macro collision with Windows GDI
#undef OPAQUE

namespace lyra
{

    /**
     * @brief Blending modes for materials.
     */
    enum struct MaterialBlendMode : uint
    {
        OPAQUE,
        MASK,
        BLEND,
    };

    /**
     * @brief Shading models supported by the material system.
     * Supports both physical-based rendering and user-defined custom material shading.
     */
    enum struct ShadingModel : uint
    {
        STANDARD   = 0,
        CLEARCOAT  = 1,
        SUBSURFACE = 2,
        UNLIT      = 3,
        CUSTOM     = 4,
    };

    /**
     * @brief A material asset defining the visual appearance of a mesh surface.
     *
     * Serialized as a USDA file (.material) using the UsdPreviewSurface shading model.
     * All USD I/O is confined to the implementation (.cpp) files.
     */
    struct MaterialAsset
    {
        static constexpr CString name = "MaterialAsset";

        static constexpr AssetTypeID type = make_uuid("e3473e70-0002-4b21-8891-2719a9c8f002");

        static auto saver() -> AssetSaverAPI;
        static auto loader() -> AssetLoaderAPI;

        // shading model and custom shader override
        ShadingModel   shading_model      = ShadingModel::STANDARD;
        ShadingModelID shading_model_id   = BuiltinShadingModels::STANDARD;
        String         custom_shader_path = ""; // optional VFS path (e.g. sys:// or app://) for custom shaders

        // pbr parameters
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
    };

    using MaterialAssetHandle = AssetHandle<MaterialAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_MATERIALASSET_H
