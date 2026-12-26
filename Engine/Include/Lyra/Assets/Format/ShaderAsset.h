#pragma once

#ifndef LYRA_ENGINE_ASSETS_FORMAT_SHADERASSET_H
#define LYRA_ENGINE_ASSETS_FORMAT_SHADERASSET_H

#include <Lyra/Assets/AMSAPI.h>
#include <Lyra/Compiler/SLCEnums.h>
#include <Lyra/Compiler/SLCUtils.h>
#include <Lyra/Graphics/RHIUtils.h>

#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{
    /**
     * @brief Compiled bytecode blob for a single shader entry point.
     */
    struct ShaderEntryBlob
    {
        String          entry_point;
        Vector<uint8_t> bytecode;
    };

    /**
     * @brief Owning bind group layout metadata extracted from shader reflection.
     */
    struct ShaderBindGroupLayoutInfo
    {
        String                          label;
        Vector<GPUBindGroupLayoutEntry> entries;
    };

    /**
     * @brief Pre-compiled shader asset (.shader) packaging target bytecode and reflection metadata.
     */
    struct ShaderAsset
    {
        static constexpr CString     name    = "ShaderAsset";
        static constexpr AssetTypeID type    = make_uuid("a1b2c3d4-0009-4e56-f789-0123a9c8f009");
        static constexpr uint        MAGIC   = 0x5248534C; // 'LSHR'
        static constexpr uint        VERSION = 1;

        static auto loader() -> AssetLoaderAPI;
        static auto saver() -> AssetSaverAPI;
        static auto cooker() -> AssetCookerAPI;

        CompileTarget                     target             = CompileTarget::SPIRV;
        Vector<ShaderEntryBlob>           entries            = {};
        Vector<ShaderBindGroupLayoutInfo> bind_group_layouts = {};
        Vector<ShaderVertexInput>         vertex_inputs;
        uint                              immediate_size = 0;

        /**
         * @brief Returns true if the asset contains at least one non-empty entry point blob.
         */
        bool valid() const;

        /**
         * @brief Look up a compiled bytecode blob by entry point name.
         */
        auto find_blob(StringView entry_point) const -> Optional<ShaderBlob>;

        /**
         * @brief Serialize this ShaderAsset to a binary .shader payload.
         */
        auto serialize_binary() const -> Vector<uint8_t>;

        /**
         * @brief Deserialize a ShaderAsset from a binary .shader payload.
         */
        static auto deserialize_binary(const uint8_t* data, usize size) -> Result<ShaderAsset>;

        /**
         * @brief Deserialize a ShaderAsset from a byte view.
         */
        static auto deserialize_binary(View<uint8_t> bytes) -> Result<ShaderAsset>;
    };

} // namespace lyra

#endif // LYRA_ENGINE_ASSETS_FORMAT_SHADERASSET_H
