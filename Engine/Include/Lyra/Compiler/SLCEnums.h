#pragma once

#ifndef LYRA_ENGINE_COMPILER_SLCENUMS_H
#define LYRA_ENGINE_COMPILER_SLCENUMS_H

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/BitFlags.h>

#undef DEBUG
namespace lyra
{

    enum struct CompileFlag : uint
    {
        NONE    = 0x0,
        DEBUG   = 0x1,
        REFLECT = 0x2,
    };

    ENABLE_BIT_FLAGS(CompileFlag);

    enum struct CompileTarget : uint
    {
        AUTO = 0,
        MSL,
        DXIL,
        SPIRV,
        HOST,
    };

} // namespace lyra

#endif // LYRA_ENGINE_COMPILER_SLCENUMS_H
