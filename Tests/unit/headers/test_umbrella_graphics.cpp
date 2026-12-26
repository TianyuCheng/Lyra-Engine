/**
 * @file test_umbrella_graphics.cpp
 * @brief Standalone isolation test for <Lyra/Graphics.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Graphics.hpp>

TEST_CASE("headers::isolation::graphics" * doctest::description("Test standalone inclusion of Graphics.hpp"))
{
    CHECK(true);
}
