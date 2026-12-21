#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_MATERIALSHADERASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_MATERIALSHADERASSET_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Assets/AMSUtils.h>
#include <Lyra/Graphics/RHIEnums.h>

#include <Lyra/Compiler/SLCEnums.h>
#include <Lyra/Compiler/SLCTypes.h>
#include <Lyra/Compiler/SLCUtils.h>

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

// macro collision with Windows GDI
#undef OPAQUE
#undef ERROR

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
     * @brief Material rendering domain.
     */
    enum struct MaterialDomain : uint
    {
        SURFACE,
        DECAL,
        VOLUME,
        POSTPROCESS,
    };

    /**
     * @brief Render passes that can specialize a MaterialShaderAsset.
     */
    enum struct MaterialPassKind : uint
    {
        FORWARD,
        SHADOW,
        VIS_TILE,
        VIS_GBUFFER,
        DEFERRED_TILE,
        PATHTRACER,
    };

    /**
     * @brief Capability flags detected during material shader reflection.
     */
    enum struct MaterialShaderCapability : uint
    {
        NONE              = 0,
        HAS_VERTEX_DEFORM = 1 << 0,
        ALPHA_TESTED      = 1 << 1,
    };

    /**
     * @brief Severity level for .matshader validation diagnostics.
     */
    enum struct MaterialValidationSeverity : uint
    {
        WARNING,
        ERROR,
    };

    /**
     * @brief Single diagnostic emitted by MaterialShaderAsset validation.
     */
    struct MaterialValidationDiagnostic
    {
        MaterialValidationSeverity severity = MaterialValidationSeverity::ERROR;
        String                     code     = {};
        String                     file     = {};
        uint                       line     = 0;
        String                     message  = {};
    };

    /**
     * @brief Aggregated result of validating a .matshader file.
     */
    struct MaterialValidationResult
    {
        Vector<MaterialValidationDiagnostic> diagnostics;

        bool ok() const
        {
            for (const auto& d : diagnostics) {
                if (d.severity == MaterialValidationSeverity::ERROR) {
                    return false;
                }
            }
            return true;
        }
    };

    /**
     * @brief Optional context for Stage 1/2/3 .matshader validation.
     */
    struct MaterialValidationOptions
    {
        FileLoader*            fs_loader    = nullptr; ///< If non-null, verifies lyra:shaderModule resolves via VFS.
        Compiler*              compiler     = nullptr; ///< If non-null, compiles & validates IMaterialShader contract via Slang.
        const HashSet<String>* existing_ids = nullptr; ///< If non-null, checks info:id uniqueness against existing shader IDs.
    };

    /**
     * @brief Configuration descriptor passed via AssetConfigContext to the .matshader cooker.
     */
    struct MaterialShaderCookerDescriptor
    {
        static constexpr AssetTypeID type = make_uuid("e3473e70-0012-4b21-8891-2719a9c8f012");

        Compiler              compiler  = {};
        FileLoader*           fs_loader = nullptr;
        Vector<CompileTarget> targets   = {};
    };

    /**
     * @brief A material shader archetype asset (.matshader) defining a shading model
     *        (PBR, NPR/Toon, displacement, etc.) and default render state.
     *
     * Serialized as a thin USDA file referencing a Slang module and IMaterialShader struct.
     * Built-in and user custom shading models are loaded through this exact same asset type.
     */
    struct MaterialShaderAsset
    {
        static constexpr CString     name = "MaterialShaderAsset";
        static constexpr AssetTypeID type = make_uuid("e3473e70-0011-4b21-8891-2719a9c8f011");

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;
        static auto cooker() -> AssetCookerAPI;

        /**
         * @brief Validate a .matshader USDA source string (schema, VFS paths, and optional Slang contract).
         */
        static auto validate_source(
            StringView                       usda_source,
            StringView                       source_name,
            const MaterialValidationOptions& options    = {},
            MaterialShaderAsset*             out_parsed = nullptr) -> MaterialValidationResult;

        /**
         * @brief Validate a .matshader file on disk or via VFS.
         */
        static auto validate_file(
            const Path&                      file_path,
            const MaterialValidationOptions& options    = {},
            MaterialShaderAsset*             out_parsed = nullptr) -> MaterialValidationResult;

        // Identity & Slang reference (from .matshader USDA)
        String            shader_id     = "lyra:Standard"; ///< Namespaced info:id (e.g. "lyra:Clearcoat", "game:Toon")
        String            shader_name   = "Standard";      ///< Prim / display name
        String            shader_module = "";              ///< VFS path to .slang module (e.g. "sys://Shaders/Shading/BuiltinShading.slang")
        String            shader_type   = "";              ///< Slang struct name implementing IMaterialShader
        MaterialDomain    domain        = MaterialDomain::SURFACE;
        MaterialBlendMode blend_mode    = MaterialBlendMode::OPAQUE;
        GPUCullMode       cull_mode     = GPUCullMode::BACK;
        bool              depth_write   = true;
        bool              depth_test    = true;

        // Reflected metadata (from AMS metadata JSON when cooked, or Slang reflection in dev mode)
        uint                     capabilities = 0;
        uint                     params_size  = 0;
        Vector<ShaderParamField> params       = {};

        // Pass -> compiled ShaderAsset GUID (resolved for active RHI CompileTarget)
        HashMap<MaterialPassKind, AssetID> pass_shaders = {};
    };

    using MaterialShaderAssetHandle = AssetHandle<MaterialShaderAsset>;

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_MATERIALSHADERASSET_H
