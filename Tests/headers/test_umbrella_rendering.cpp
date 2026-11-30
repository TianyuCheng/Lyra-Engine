/**
 * @file test_umbrella_rendering.cpp
 * @brief Standalone isolation test for <Lyra/Rendering.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Rendering.hpp>

TEST_CASE("headers::isolation::rendering" * doctest::description("Test standalone inclusion of Rendering.hpp"))
{
    CHECK(true);
}
