#pragma once

#ifndef LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H
#define LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H

#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    constexpr uint HOST_SHADER_MAGIC   = 0x534C4843; // 'SLHC'
    constexpr uint HOST_SHADER_VERSION = 1;

    constexpr ushort HOST_SHADER_FLAG_HAS_BARRIER = 1u << 0;
    constexpr ushort HOST_SHADER_FLAG_HAS_LDS     = 1u << 1;

    /**
     * @brief Runtime callback table injected by SoftGPU into loaded host shader shared libraries.
     *
     * Must match the `LyraSoftRuntime` layout defined in Slang's host C++ prelude.
     */
    struct LyraSoftRuntime
    {
        void (*group_barrier)() = nullptr;
        void* (*get_lds)()      = nullptr;
    };

    struct HostParamBinding
    {
        ushort  block_offset  = 0xFFFF;
        ushort  offset        = 0;
        ushort  size          = 0;
        uint8_t set           = 0;
        uint8_t binding       = 0;
        uint8_t is_immediates = 0;
        uint8_t padding       = 0;
    };

    /**
     * @brief Internal metadata trailer appended to compiled CompileTarget::HOST shader blobs.
     *
     * Shared privately between the Slang compiler plugin and SoftGPU RHI plugin.
     * Appended immediately after `code_size` bytes of compiled host shared library code.
     */
    struct HostShaderMetadata
    {
        uint             param_count         = 0;
        ushort           depth_offset        = 0xFFFF;
        ushort           flags               = 0;
        uint             threadgroup_size[3] = {1, 1, 1};
        HostParamBinding params[32]          = {};
        char             name[64]            = {};
        char             symbol[64]          = {};
        ulong            lib_hash_hi         = 0;
        ulong            lib_hash_lo         = 0;
        uint             code_size           = 0;
        uint             version             = HOST_SHADER_VERSION;
        uint             magic               = HOST_SHADER_MAGIC;
        uint             reserved            = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H
