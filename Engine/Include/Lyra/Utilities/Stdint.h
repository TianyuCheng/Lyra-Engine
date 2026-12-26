#pragma once

#ifndef LYRA_ENGINE_UTILITIES_STDINT_H
#define LYRA_ENGINE_UTILITIES_STDINT_H

#include <cstddef>
#include <cstdint>

namespace lyra
{
    using byte   = int8_t;
    using ubyte  = uint8_t;
    using ushort = uint16_t;
    using uint   = uint32_t;
    using ulong  = uint64_t;

    using usize = size_t;
    using isize = ptrdiff_t;
} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_STDINT_H
