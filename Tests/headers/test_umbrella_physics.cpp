/**
 * @file test_umbrella_physics.cpp
 * @brief Standalone isolation test for <Lyra/Physics.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Physics.hpp>

TEST_CASE("headers::isolation::physics" * doctest::description("Test standalone inclusion of Physics.hpp"))
{
    CHECK(true);
}
