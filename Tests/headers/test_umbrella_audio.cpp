/**
 * @file test_umbrella_audio.cpp
 * @brief Standalone isolation test for <Lyra/Audio.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/Audio.hpp>

TEST_CASE("headers::isolation::audio" * doctest::description("Test standalone inclusion of Audio.hpp"))
{
    CHECK(true);
}
