/**
 * @file test_umbrella_job_system.cpp
 * @brief Standalone isolation test for <Lyra/JobSystem.hpp>.
 * Ensures this header is self-contained and not overshadowed by other headers.
 */
#include <doctest/doctest.h>
#include <Lyra/JobSystem.hpp>

TEST_CASE("headers::isolation::job_system" * doctest::description("Test standalone inclusion of JobSystem.hpp"))
{
    CHECK(true);
}
