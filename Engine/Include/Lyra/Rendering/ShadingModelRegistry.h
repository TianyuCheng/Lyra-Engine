#pragma once

#ifndef LYRA_ENGINE_RENDERING_SHADING_MODEL_REGISTRY_H
#define LYRA_ENGINE_RENDERING_SHADING_MODEL_REGISTRY_H

#include <Lyra/Utilities/GUID.h>
#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Compiler/SLCUtils.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    struct MaterialShaderAsset;

    using ShadingModelID = GUID;

    namespace BuiltinShadingModels
    {
        inline constexpr ShadingModelID STANDARD   = 0x1001ull;
        inline constexpr ShadingModelID CLEARCOAT  = 0x1002ull;
        inline constexpr ShadingModelID SUBSURFACE = 0x1003ull;
        inline constexpr ShadingModelID UNLIT      = 0x1004ull;
    } // namespace BuiltinShadingModels

    /**
     * @brief description of a registered shading model archetype.
     */
    struct ShadingModelInfo
    {
        ShadingModelID           id;
        ushort                   slot      = 0;
        String                   shader_id = ""; ///< Namespaced info:id (e.g. "lyra:Standard", "game:Toon")
        String                   name;
        Path                     shader_module_path;
        String                   struct_name;
        uint                     params_size = 0; ///< Reflected byte size of TMat::Params (16-byte aligned)
        Vector<ShaderParamField> params;          ///< Reflected fields of TMat::Params
    };

    /**
     * @brief centralized registry treating built-in and user custom shading models equally.
     */
    struct ShadingModelRegistry
    {
    public:
        static void register_model(const ShadingModelInfo& info);
        static auto register_matshader(ShadingModelID id, const MaterialShaderAsset& asset) -> ShadingModelInfo;
        static auto get_model(ShadingModelID id) -> Optional<ShadingModelInfo>;
        static void set_params_layout(ShadingModelID id, const ShaderStructLayout& layout);
        static auto resolve_id(StringView shader_id) -> Optional<ShadingModelID>;
        static auto get_slot(ShadingModelID id) -> ushort;
        static auto all_models() -> Vector<ShadingModelInfo>;

        static void init();
        static void shutdown();
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_SHADING_MODEL_REGISTRY_H
