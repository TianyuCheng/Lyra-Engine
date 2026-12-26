/**
 * @file test_umbrella_input_system.cpp
 * @brief Standalone isolation test for <Lyra/InputSystem.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/InputSystem.hpp>

TEST_CASE("headers::isolation::input_system" * doctest::description("Test standalone inclusion of InputSystem.hpp"))
{
    CHECK(true);
}
