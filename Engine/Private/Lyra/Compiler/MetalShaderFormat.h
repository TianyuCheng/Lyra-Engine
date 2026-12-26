#pragma once

#ifndef LYRA_ENGINE_PRIVATE_COMPILER_METALSHADERFORMAT_H
#define LYRA_ENGINE_PRIVATE_COMPILER_METALSHADERFORMAT_H

#include <Lyra/Utilities/Stdint.h>

namespace lyra
{
    constexpr uint METAL_META_MAGIC = 0x534C4D54; // 'SLMT'

    /**
     * @brief Internal metadata trailer appended to compiled CompileTarget::MSL shader blobs.
     *
     * Shared privately between the Slang compiler plugin and Metal RHI plugin.
     */
    struct MetalShaderMetadata
    {
        uint threadgroup_size[3] = {0, 0, 0};
        uint code_size           = 0;
        uint magic               = METAL_META_MAGIC;
    };

} // namespace lyra

#endif // LYRA_ENGINE_PRIVATE_COMPILER_METALSHADERFORMAT_H
