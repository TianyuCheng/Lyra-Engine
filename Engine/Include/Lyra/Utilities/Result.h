#pragma once

#ifndef LYRA_ENGINE_UTILITIES_RESULT_H
#define LYRA_ENGINE_UTILITIES_RESULT_H

#include <utility>
#include <type_traits>
#include <fmt/format.h>
#include <tl/expected.hpp>
#include <Lyra/Utilities/String.h>

namespace lyra
{
    // =========================================================================
    // Expected & Unexpected Type Aliases (matching Lyra convention for std types)
    // =========================================================================

    template <typename T, typename E>
    using Expected = tl::expected<T, E>;

    template <typename E>
    using Unexpected = tl::unexpected<E>;

    /// Synonym for Expected<T, E> for concise function signatures.
    /// Defaults error type to String if unspecified.
    template <typename T, typename E = String>
    using Result = Expected<T, E>;

    using unexpect_t = tl::unexpect_t;
    inline constexpr tl::unexpect_t unexpect{};

    template <typename E>
    using BadExpectedAccess = tl::bad_expected_access<E>;

    /// Factory function for Unexpected<E> matching std::make_unexpected / tl::make_unexpected
    template <typename E>
    constexpr tl::unexpected<std::decay_t<E>> make_unexpected(E&& e)
    {
        return tl::make_unexpected(std::forward<E>(e));
    }

    /// Factory function for Unexpected<String> using fmt::format
    template <typename... Args>
    requires(sizeof...(Args) > 0)
    tl::unexpected<String> make_unexpected(fmt::format_string<Args...> fmt_str, Args&&... args)
    {
        return tl::make_unexpected(fmt::format(fmt_str, std::forward<Args>(args)...));
    }

} // namespace lyra

#endif // LYRA_ENGINE_UTILITIES_RESULT_H
