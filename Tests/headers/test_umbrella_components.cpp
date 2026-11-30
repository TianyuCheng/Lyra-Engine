/**
 * @file test_umbrella_components.cpp
 * @brief Standalone isolation test for <Lyra/Components.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Components.hpp>

TEST_CASE("headers::isolation::components" * doctest::description("Test standalone inclusion of Components.hpp"))
{
    CHECK(true);
}
