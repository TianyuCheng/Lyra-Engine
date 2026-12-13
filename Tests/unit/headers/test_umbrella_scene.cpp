/**
 * @file test_umbrella_scene.cpp
 * @brief Standalone isolation test for <Lyra/Scene.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Scene.hpp>

TEST_CASE("headers::isolation::scene" * doctest::description("Test standalone inclusion of Scene.hpp"))
{
    CHECK(true);
}
