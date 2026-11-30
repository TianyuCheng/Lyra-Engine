/**
 * @file test_umbrella_geometry.cpp
 * @brief Standalone isolation test for <Lyra/Geometry.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Geometry.hpp>

TEST_CASE("headers::isolation::geometry" * doctest::description("Test standalone inclusion of Geometry.hpp"))
{
    CHECK(true);
}
