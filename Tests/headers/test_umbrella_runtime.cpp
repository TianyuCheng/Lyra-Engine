/**
 * @file test_umbrella_runtime.cpp
 * @brief Standalone isolation test for <Lyra/Runtime.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Runtime.hpp>

TEST_CASE("headers::isolation::runtime" * doctest::description("Test standalone inclusion of Runtime.hpp"))
{
    CHECK(true);
}
