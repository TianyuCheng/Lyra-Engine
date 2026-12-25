#pragma once

#ifndef LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H
#define LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H

#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    constexpr uint HOST_SHADER_MAGIC   = 0x534C4843; // 'SLHC'
    constexpr uint HOST_SHADER_VERSION = 1;

    constexpr uint  HOST_SHADER_MAX_PARAMS         = 32;
    constexpr uint  HOST_SHADER_MAX_VARYING_FLOATS = 16;
    constexpr usize HOST_SHADER_MAX_LDS_BYTES      = 65536;

    constexpr ushort HOST_SHADER_FLAG_HAS_BARRIER = 1u << 0;
    constexpr ushort HOST_SHADER_FLAG_HAS_LDS     = 1u << 1;

    /**
     * @brief Output payload for SoftGPU inline ray query calls (`RayQuery::TraceRayInline`).
     *
     * Must match `__LyraRayQueryResult` in Slang's host C++ prelude.
     */
    struct LyraRayQueryResult
    {
        uint  status       = 0;
        float hit_t        = 0.0f;
        float bary_u       = 0.0f;
        float bary_v       = 0.0f;
        uint  instance_id  = 0;
        uint  geometry_id  = 0;
        uint  primitive_id = 0;
        uint  front_face   = 1;
    };

    /**
     * @brief Runtime callback table injected by SoftGPU into loaded host shader shared libraries.
     *
     * Must match the `__LyraSoftRuntime` layout defined in Slang's host C++ prelude.
     */
    struct LyraSoftRuntime
    {
        void (*group_barrier)() = nullptr;
        void* (*get_lds)()      = nullptr;
        void (*trace_ray_inline)(
            const void*         tlas,
            uint                flags,
            uint                ray_mask,
            const float         origin[3],
            const float         direction[3],
            float               t_min,
            float               t_max,
            LyraRayQueryResult* out_result) = nullptr;
    };

    static_assert(sizeof(LyraRayQueryResult) == 32, "LyraRayQueryResult must match __LyraRayQueryResult in SlangHostPrelude.h");
    static_assert(sizeof(LyraSoftRuntime) == sizeof(void*) * 3, "LyraSoftRuntime must match __LyraSoftRuntime in SlangHostPrelude.h");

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
        uint             param_count                    = 0;
        ushort           depth_offset                   = 0xFFFF;
        ushort           flags                          = 0;
        uint             threadgroup_size[3]            = {1, 1, 1};
        HostParamBinding params[HOST_SHADER_MAX_PARAMS] = {};
        char             name[64]                       = {};
        char             symbol[64]                     = {};
        ulong            lib_hash_hi                    = 0;
        ulong            lib_hash_lo                    = 0;
        uint             code_size                      = 0;
        uint             version                        = HOST_SHADER_VERSION;
        uint             magic                          = HOST_SHADER_MAGIC;
        uint             reserved                       = 0;
    };

} // namespace lyra

#endif // LYRA_ENGINE_PRIVATE_COMPILER_HOSTSHADERFORMAT_H
