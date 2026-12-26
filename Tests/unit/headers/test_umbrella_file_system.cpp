/**
 * @file test_umbrella_file_system.cpp
 * @brief Standalone isolation test for <Lyra/FileSystem.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/FileSystem.hpp>

TEST_CASE("headers::isolation::file_system" * doctest::description("Test standalone inclusion of FileSystem.hpp"))
{
    CHECK(true);
}
