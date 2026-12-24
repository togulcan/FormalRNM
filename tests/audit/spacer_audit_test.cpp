// SPDX-License-Identifier: MIT
//
// Spacer verdicts against the other engines.

#include "audit_designs.hpp"
#include "trace_validator.hpp"

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <exception>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::audit;

// Read by LeakSanitizer, unused in other builds. Suppresses one leak in Z3 (4.16.0, and master as
// of 2026-12-24): when a time limit expires in `spacer::context::create_children`
// (src/muz/spacer/spacer_context.cpp), the exception skips the `dealloc(deriv)` for the
// `derivation` that it has allocated but not yet handed to `kid->set_derivation(deriv)`.
// No upstream issue was found for it; it is not the leak of Z3 PR #10199. Remove this once Z3
// holds `deriv` in a `scoped_ptr`.
//
// It matches only with the ASAN_OPTIONS that tests/CMakeLists.txt sets for "audit: spacer".
extern "C" const char* __lsan_default_suppressions();
extern "C" const char* __lsan_default_suppressions() {
    return "leak:spacer::context::create_children\n";
}

TEST_CASE("Verification audit: Spacer verdicts against deep BMC, k-Induction, and trace replay",
          "[audit][spacer]") {
    const auto designs = collectAllDesigns();

    struct DesignRun {
        TransitionSystem ts;
        CheckReport spacer, kind;
        std::map<std::string, CheckReport> deep; ///< BMC for each property proven by Spacer.
        std::exception_ptr error;
    };
    std::vector<DesignRun> runs(designs.size());
    for (size_t d = 0; d < designs.size(); ++d) {
        FrontendOptions fopts;
        fopts.files = {designs[d].string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());
        runs[d].ts = convert(*elab.design, convertOptionsFor(designs[d]));
    }

    // Spacer may time out on some properties; that weakens a verdict but never makes it wrong.
    auto solve = [](DesignRun& run) {
        run.spacer = check(run.ts, {.depth = 4,
                                    .engine = Engine::Spacer,
                                    .checkVacuity = false,
                                    .timeoutMs = 1000});
        run.kind = check(run.ts, {.depth = 6,
                                  .engine = Engine::KInduction,
                                  .checkVacuity = false,
                                  .timeoutMs = 5000});
        for (const auto& r : run.spacer.results) {
            const bool closed = r.status == CheckStatus::Proven ||
                                r.detail.find("at any depth") != std::string::npos;
            if (closed) {
                run.deep[r.name] = check(run.ts, {.depth = 16,
                                                  .property = r.name,
                                                  .checkVacuity = false,
                                                  .timeoutMs = 5000});
            }
        }
    };
    {
        std::atomic<size_t> nextRun{0};
        std::vector<std::jthread> pool;
        const unsigned workers = std::clamp(std::thread::hardware_concurrency(), 1u, 6u);
        for (unsigned w = 0; w < workers; ++w) {
            pool.emplace_back([&] {
                for (size_t d = nextRun++; d < runs.size(); d = nextRun++) {
                    try {
                        solve(runs[d]);
                    } catch (...) {
                        runs[d].error = std::current_exception();
                    }
                }
            });
        }
    }

    size_t proven = 0, deepTraces = 0, traces = 0, incomplete = 0;
    for (size_t d = 0; d < designs.size(); ++d) {
        if (runs[d].error)
            std::rethrow_exception(runs[d].error);
        const DesignRun& run = runs[d];
        TraceValidator validator(run.ts);
        REQUIRE(run.spacer.results.size() == run.kind.results.size());
        for (size_t i = 0; i < run.spacer.results.size(); ++i) {
            const auto& r = run.spacer.results[i];
            const auto& k = run.kind.results[i];
            INFO("Property: " << designs[d].filename().string() << "::" << r.name << " " << r.detail);
            if (auto it = run.deep.find(r.name); it != run.deep.end()) {
                REQUIRE(it->second.results.size() == 1);
                CHECK(it->second.results[0].status != CheckStatus::Fail);
                CHECK(it->second.results[0].status != CheckStatus::Covered);
                CHECK(k.status != CheckStatus::Fail);
                CHECK(k.status != CheckStatus::Covered);
                ++proven;
            }
            if (r.status == CheckStatus::Fail || r.status == CheckStatus::Covered) {
                CHECK(k.status != CheckStatus::Proven);
                const Property* prop = findPropertyByName(run.ts, r.name);
                REQUIRE(prop != nullptr);
                REQUIRE(r.cex.has_value());
                const auto kind = r.isCover() ? TraceValidator::TraceKind::CoverHit
                                              : TraceValidator::TraceKind::AssertFail;
                if (r.cex->hasUnknownSignals) {
                    // Filling in signals outside the cone of influence ran out of time, which
                    // must be announced. Replay a complete trace of the same property instead.
                    CHECK_FALSE(r.cex->warning.empty());
                    const auto full = check(run.ts, {.depth = r.cex->failCycle + 1,
                                                     .property = r.name,
                                                     .enableCoi = false,
                                                     .checkVacuity = false});
                    REQUIRE(full.results.size() == 1);
                    CHECK(full.results[0].status == r.status);
                    REQUIRE(full.results[0].cex.has_value());
                    CHECK(validator.validate(*full.results[0].cex, *prop, kind) == "");
                    ++incomplete;
                } else {
                    CHECK(validator.validate(*r.cex, *prop, kind) == "");
                }
                ++traces;
                if (r.cex->failCycle >= 4)
                    ++deepTraces;
            }
        }
    }
    CHECK(proven >= 60);
    CHECK(traces >= 60);
    CHECK(deepTraces >= 3);
    std::cout << "[SPACER AUDIT SUMMARY] proven=" << proven << " traces=" << traces
              << " incomplete=" << incomplete << " beyond_bmc_depth=" << deepTraces << "\n";
}
