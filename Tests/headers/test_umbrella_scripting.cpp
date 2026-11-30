/**
 * @file test_umbrella_scripting.cpp
 * @brief Standalone isolation test for <Lyra/Scripting.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Scripting.hpp>

TEST_CASE("headers::isolation::scripting" * doctest::description("Test standalone inclusion of Scripting.hpp"))
{
    CHECK(true);
}
