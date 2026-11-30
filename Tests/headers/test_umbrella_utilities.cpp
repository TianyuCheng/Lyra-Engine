/**
 * @file test_umbrella_utilities.cpp
 * @brief Standalone isolation test for <Lyra/Utilities.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Utilities.hpp>

TEST_CASE("headers::isolation::utilities" * doctest::description("Test standalone inclusion of Utilities.hpp"))
{
    CHECK(true);
}
