/**
 * @file test_umbrella_windowing.cpp
 * @brief Standalone isolation test for <Lyra/Windowing.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Windowing.hpp>

TEST_CASE("headers::isolation::windowing" * doctest::description("Test standalone inclusion of Windowing.hpp"))
{
    CHECK(true);
}
