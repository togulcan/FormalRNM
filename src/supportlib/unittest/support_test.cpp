// SPDX-License-Identifier: MIT
#include "parallel.hpp"
#include "parse_number.hpp"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace formalrnm;

TEST_CASE("parseUint accepts whole decimal numbers within the bounds only", "[support]") {
    CHECK(parseUint<uint32_t>("0") == 0u);
    CHECK(parseUint<uint32_t>("4294967295") == std::numeric_limits<uint32_t>::max());
    CHECK(parseUint<uint32_t>("7", 1, 7) == 7u);
    CHECK_FALSE(parseUint<uint32_t>("8", 1, 7));
    CHECK_FALSE(parseUint<uint32_t>("0", 1, 7));
    CHECK_FALSE(parseUint<uint32_t>("4294967296"));
    CHECK(parseUint<uint64_t>("18446744073709551615") == std::numeric_limits<uint64_t>::max());
    CHECK_FALSE(parseUint<uint64_t>("18446744073709551616"));
    for (const char* bad : {"", " 1", "1 ", "+1", "-1", "1x", "0x10", "1.0"})
        CHECK_FALSE(parseUint<uint64_t>(bad));
}

TEST_CASE("runParallel runs every task once and rethrows the first exception", "[support]") {
    for (const uint32_t jobs : {0u, 1u, 3u, 64u}) {
        std::vector<std::atomic<int>> runs(50);
        runParallel(runs.size(), jobs, [&](size_t i) { ++runs[i]; });
        for (const auto& n : runs)
            CHECK(n == 1);

        CHECK_THROWS_AS(runParallel(50, jobs,
                                    [](size_t i) {
                                        if (i == 7)
                                            throw std::runtime_error("task 7");
                                    }),
                        std::runtime_error);
    }
    runParallel(0, 4, [](size_t) { FAIL("there is no task to run"); });
}

TEST_CASE("resolveWorkerCount never starts more workers than tasks", "[support]") {
    CHECK(resolveWorkerCount(8, 0) == 1);
    CHECK(resolveWorkerCount(8, 1) == 1);
    CHECK(resolveWorkerCount(8, 3) == 3);
    CHECK(resolveWorkerCount(2, 3) == 2);
    CHECK(resolveWorkerCount(0, 100) >= 1);
}
