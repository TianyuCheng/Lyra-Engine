#pragma once

#ifndef LYRA_ENGINE_RENDERING_MATERIAL_SHADER_COMPILER_H
#define LYRA_ENGINE_RENDERING_MATERIAL_SHADER_COMPILER_H

#include <Lyra/Compiler/ShaderCache.h>
#include <Lyra/Assets/Format/MaterialAsset.h>
#include <Lyra/Assets/Format/MaterialShaderAsset.h>

#include <Lyra/Rendering/MaterialParams.h>
#include <Lyra/Rendering/MaterialTextureTable.h>
#include <Lyra/Rendering/ShadingModelRegistry.h>

#include <Lyra/Utilities/Path.h>
#include <Lyra/Utilities/Result.h>
#include <Lyra/Utilities/String.h>
#include <Lyra/Utilities/Collections.h>

namespace lyra
{

    /**
     * @brief Specializes render pass templates against any registered IMaterialShader
     *        (built-in or custom) and packs reflected MaterialAsset parameters for GPU upload.
     */
    struct MaterialShaderCompiler
    {
        /**
         * @brief Convert a VFS shader path (e.g. "sys://Shaders/Shading/Clearcoat.slang")
         *        to a Slang import module name ("Shading.Clearcoat").
         */
        static auto slang_module_name(const Path& shader_path) -> String;

        /**
         * @brief Generate the Slang specialization shim binding a pass template to an IMaterialShader type.
         */
        static auto generate_pass_shim(MaterialPassKind pass, const ShadingModelInfo& info) -> String;

        /**
         * @brief Compile a specialized shader module for a given render pass and ShadingModelInfo.
         */
        static auto specialize_pass(
            Compiler                compiler,
            MaterialPassKind        pass,
            const ShadingModelInfo& info) -> Result<Own<ShaderModule>>;

        static auto specialize_asset(
            Compiler compiler, ShaderCache* cache, FileLoader* loader, CompileTarget target,
            MaterialPassKind pass, const ShadingModelInfo& info) -> Result<ShaderAsset>;

        /**
         * @brief Reflect the Params struct layout for a ShadingModelInfo using Slang reflection.
         */
        static auto reflect_params_layout(
            Compiler                compiler,
            const ShadingModelInfo& info) -> Result<ShaderStructLayout>;

        /**
         * @brief Pack a MaterialAsset's generic parameter and texture overrides into a 16-byte aligned
         *        GPU byte buffer purely from reflected ShaderParamField offsets.
         */
        static auto pack_params(
            const MaterialAsset&        material,
            View<ShaderParamField>      fields,
            uint                        params_size,
            const MaterialTextureTable* textures = nullptr) -> Vector<uint8_t>;

        static auto pack_params(
            const MaterialAsset&        material,
            const MaterialShaderAsset&  shader,
            const MaterialTextureTable* textures = nullptr) -> Vector<uint8_t>;

        static auto pack_params(
            const MaterialAsset&        material,
            const ShadingModelInfo&     info,
            const MaterialTextureTable* textures = nullptr) -> Vector<uint8_t>;

        /**
         * @brief Pack a transitional MaterialParams struct using the ShadingModelRegistry's
         *        reflected Params layout and append it (16-byte aligned) to out_buffer.
         */
        static auto pack_material_params(
            ShadingModelID        model_id,
            const MaterialParams& mp,
            Vector<uint8_t>&      out_buffer) -> uint;

        /**
         * @brief Append pre-packed GPU Params bytes into a 16-byte aligned ByteAddressBuffer
         *        backing vector, returning the byte offset.
         */
        static auto append_packed_params(
            View<uint8_t>    bytes,
            Vector<uint8_t>& out_buffer) -> uint;
    };

} // namespace lyra

#endif // LYRA_ENGINE_RENDERING_MATERIAL_SHADER_COMPILER_H
