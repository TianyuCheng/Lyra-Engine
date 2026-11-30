/**
 * @file test_umbrella_assets.cpp
 * @brief Standalone isolation test for <Lyra/Assets.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Assets.hpp>

TEST_CASE("headers::isolation::assets" * doctest::description("Test standalone inclusion of Assets.hpp"))
{
    CHECK(true);
}
