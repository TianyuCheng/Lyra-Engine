#pragma once

#ifndef LYRA_ENGINE_UTILITIES_HASH_H
#define LYRA_ENGINE_UTILITIES_HASH_H

#include <iomanip>
#include <sstream>
#include <functional>
#include <type_traits>

#include <Lyra/Utilities/Stdint.h>
#include <Lyra/Utilities/String.h>

namespace lyra
{

    template <typename T>
    constexpr void hash_combine(std::size_t& seed, const T& v)
    {
        if constexpr (std::is_integral_v<T>) {
            seed ^= static_cast<std::size_t>(v) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        } else {
            seed ^= std::hash<T>()(v) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
        }
    }

    /**
     * @brief Deterministic 128-bit content hash for persistent cache keys.
     *
     * Unlike std::hash, produces identical digests across processes, platforms,
     * and C++ standard library implementations.
     */
    struct Hash128
    {
        uint64_t h1 = 0xcbf29ce484222325ULL;
        uint64_t h2 = 0x100000001b3ULL ^ 0x9e3779b97f4a7c15ULL;

        /**
         * @brief Mix an arbitrary byte buffer into the 128-bit digest.
         */
        void mix_bytes(const void* data, usize size)
        {
            if (data == nullptr || size == 0) return;
            const auto* bytes = reinterpret_cast<const uint8_t*>(data);
            for (usize i = 0; i < size; ++i) {
                h1 ^= bytes[i];
                h1 *= 0x100000001b3ULL;

                h2 ^= static_cast<uint64_t>(bytes[i]) + 0x9e3779b97f4a7c15ULL + (h2 << 6) + (h2 >> 2);
                h2 *= 0xbf58476d1ce4e5b9ULL;
            }
        }

        /**
         * @brief Mix a 32-bit unsigned integer into the 128-bit digest.
         */
        void mix_u32(uint32_t v)
        {
            mix_bytes(&v, sizeof(v));
        }

        /**
         * @brief Mix a length-prefixed string view into the 128-bit digest.
         */
        void mix_str(StringView s)
        {
            mix_u32(static_cast<uint32_t>(s.size()));
            if (!s.empty()) {
                mix_bytes(s.data(), s.size());
            }
        }

        /**
         * @brief Format the 128-bit digest as a 32-character lowercase hex string.
         */
        String hex() const
        {
            std::ostringstream ss;
            ss << std::hex << std::setfill('0') << std::setw(16) << h1 << std::setw(16) << h2;
            return ss.str();
        }
    };

} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_HASH_H
