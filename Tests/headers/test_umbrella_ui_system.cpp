/**
 * @file test_umbrella_ui_system.cpp
 * @brief Standalone isolation test for <Lyra/UISystem.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/UISystem.hpp>

TEST_CASE("headers::isolation::ui_system" * doctest::description("Test standalone inclusion of UISystem.hpp"))
{
    CHECK(true);
}
