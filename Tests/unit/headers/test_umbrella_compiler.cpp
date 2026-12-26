/**
 * @file test_umbrella_compiler.cpp
 * @brief Standalone isolation test for <Lyra/Compiler.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Compiler.hpp>

TEST_CASE("headers::isolation::compiler" * doctest::description("Test standalone inclusion of Compiler.hpp"))
{
    CHECK(true);
}
