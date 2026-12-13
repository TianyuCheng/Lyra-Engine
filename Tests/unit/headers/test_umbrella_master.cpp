/**
 * @file test_umbrella_master.cpp
 * @brief Standalone isolation test for <Lyra/Lyra.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Lyra.hpp>

TEST_CASE("headers::isolation::master" * doctest::description("Test standalone inclusion of Lyra.hpp"))
{
    CHECK(true);
}
