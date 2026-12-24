// SPDX-License-Identifier: MIT
//
// Independent Verification Audit Suite for FormalRNM:
//   1. Z3-free arbitrary-precision concrete IR evaluator (BigInt / BigRat / BitVec)
//      that replays every FAIL counterexample, COVERED witness, and vacuity trigger
//      witness against the TransitionSystem IR without touching Z3.
//   2. Metamorphic cross-checks across all 40 SV-RNM designs:
//      - BMC (COI=ON) == BMC (COI=OFF) (status + exact failCycle)
//      - k-Induction (COI=ON) == k-Induction (COI=OFF)
//      - k-Induction PROVEN => deeper BMC never FAILs
//      - BMC FAIL/COVERED at cycle t => k-Induction FAIL/COVERED at cycle t
//   3. Global assumption consistency & vacuity audit across all 40 SV-RNM designs.

#include "audit_designs.hpp"
#include "trace_validator.hpp"

#include "bmc.hpp"
#include "convert.hpp"
#include "frontend.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <exception>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::audit;

TEST_CASE("TraceValidator BigInt and BigRat exact arithmetic self-test", "[audit]") {
    CHECK(BigRat::parse("121/50") == BigRat::parse("2.42"));
    CHECK(BigRat::parse("-3/2") == BigRat::parse("-1.5"));
    CHECK(BigRat::parse("(- 3/2)") == BigRat::parse("-1.5"));

    // IEEE 1800 $rtoi truncation toward zero vs implicit round half away from zero.
    CHECK(BigRat::parse("2.5").truncToInt() == BigInt::fromInt64(2));
    CHECK(BigRat::parse("-2.5").truncToInt() == BigInt::fromInt64(-2));
    CHECK(BigRat::parse("2.5").roundHalfAwayFromZero() == BigInt::fromInt64(3));
    CHECK(BigRat::parse("-2.5").roundHalfAwayFromZero() == BigInt::fromInt64(-3));
    CHECK(BigRat::parse("-2.49").roundHalfAwayFromZero() == BigInt::fromInt64(-2));
    CHECK(BigRat::parse("-0.99").truncToInt() == BigInt::fromInt64(0));

    // Signed/unsigned bit-vector round-trip.
    auto bitsNeg5 = BigInt::fromInt64(-5).toBits(4); // 4'b1011
    CHECK(BigInt::fromBits(bitsNeg5, true) == BigInt::fromInt64(-5));
    CHECK(BigInt::fromBits(bitsNeg5, false) == BigInt::fromInt64(11));
}

TEST_CASE("Verification audit: COI invariance, BMC vs k-Induction soundness, and Z3-free trace replay across all designs",
          "[audit]") {
    auto designs = collectAllDesigns();
    REQUIRE(designs.size() >= 40);

    size_t totalPropsChecked = 0;
    size_t totalCexValidated = 0;
    size_t totalCoversValidated = 0;
    size_t totalProvenCrossChecked = 0;

    constexpr uint32_t kAuditDepth = 12;
    constexpr uint32_t kDeepCheckDepth = 18;

    // Solver runs dominate the runtime and are independent per design, so they run on a small
    // worker pool; all assertions below stay on the main thread (Catch2 is not thread-safe).
    struct DesignRun {
        TransitionSystem ts;
        CheckReport bmcOn, bmcOff, kindOn, kindOff;
        std::map<std::string, CheckReport> deep; ///< Deeper BMC for each PROVEN property.
        std::exception_ptr error;
    };
    std::vector<DesignRun> runs(designs.size());
    for (size_t d = 0; d < designs.size(); ++d) {
        INFO("Design: " << designs[d].filename().string());
        FrontendOptions fopts;
        fopts.files = {designs[d].string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());
        runs[d].ts = convert(*elab.design, convertOptionsFor(designs[d]));
    }

    auto solve = [&](DesignRun& run) {
        const TransitionSystem& ts = run.ts;
        CheckOptions optBmcCoi{.depth = kAuditDepth,
                               .engine = Engine::Bmc,
                               .enableCoi = true,
                               .checkVacuity = false,
                               .jobs = 1};
        CheckOptions optBmcNoCoi{.depth = kAuditDepth,
                                 .engine = Engine::Bmc,
                                 .enableCoi = false,
                                 .checkVacuity = false,
                                 .jobs = 1};
        CheckOptions optKindCoi{.depth = kAuditDepth,
                                .engine = Engine::KInduction,
                                .enableCoi = true,
                                .checkVacuity = false,
                                .simplePath = true,
                                .jobs = 1};
        CheckOptions optKindNoCoi{.depth = kAuditDepth,
                                  .engine = Engine::KInduction,
                                  .enableCoi = false,
                                  .checkVacuity = false,
                                  .simplePath = true,
                                  .jobs = 1};

        run.bmcOn = check(ts, optBmcCoi);
        run.bmcOff = check(ts, optBmcNoCoi);
        run.kindOn = check(ts, optKindCoi);
        run.kindOff = check(ts, optKindNoCoi);
        for (const auto& r : run.kindOn.results) {
            if (r.status == CheckStatus::Proven) {
                run.deep[r.name] = check(ts, {.depth = kDeepCheckDepth,
                                              .property = r.name,
                                              .engine = Engine::Bmc,
                                              .enableCoi = true,
                                              .checkVacuity = false});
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

    for (size_t d = 0; d < designs.size(); ++d) {
        const std::string tag = designs[d].filename().string();
        INFO("Design: " << tag);
        if (runs[d].error)
            std::rethrow_exception(runs[d].error);
        const TransitionSystem& ts = runs[d].ts;
        TraceValidator validator(ts);
        const auto& [tsUnused, bmcOn, bmcOff, kindOn, kindOff, deep, errUnused] = runs[d];

        REQUIRE(bmcOn.results.size() == bmcOff.results.size());
        REQUIRE(bmcOn.results.size() == kindOn.results.size());
        REQUIRE(kindOn.results.size() == kindOff.results.size());

        for (size_t i = 0; i < bmcOn.results.size(); ++i) {
            const auto& rBmcOn = bmcOn.results[i];
            const auto& rBmcOff = bmcOff.results[i];
            const auto& rKindOn = kindOn.results[i];
            const auto& rKindOff = kindOff.results[i];
            ++totalPropsChecked;

            INFO("Property: " << tag << "::" << rBmcOn.name);

            // 1. COI invariance for BMC (status + exact cycle).
            CHECK(rBmcOn.status == rBmcOff.status);
            if (rBmcOn.cex && rBmcOff.cex)
                CHECK(rBmcOn.cex->failCycle == rBmcOff.cex->failCycle);

            // 2. COI soundness/monotonicity for k-Induction:
            //    Fail/Covered/Unreachable must match identically (with exact fail/cover cycle).
            //    With simple-path enabled, COI pruning shrinks the state vector so `rKindOn`
            //    can prove `Proven` on properties where unpruned `rKindOff` gets bounded `Pass`
            //    (e.g., unrelated free-running counters/reals outside the cone); conversely,
            //    anything `Proven` without COI must also be `Proven` with COI.
            if (rKindOff.status == CheckStatus::Proven) {
                CHECK(rKindOn.status == CheckStatus::Proven);
            } else if (rKindOn.status == CheckStatus::Proven) {
                CHECK((rKindOff.status == CheckStatus::Proven ||
                       rKindOff.status == CheckStatus::Pass));
            } else {
                CHECK(rKindOn.status == rKindOff.status);
            }
            if (rKindOn.cex && rKindOff.cex)
                CHECK(rKindOn.cex->failCycle == rKindOff.cex->failCycle);

            // 3. Cross-engine soundness: BMC vs k-Induction.
            if (rKindOn.status == CheckStatus::Proven) {
                CHECK(rBmcOn.status == CheckStatus::Pass);
                // Cross-check every PROVEN assertion against deeper BMC!
                const CheckReport& deepRep = deep.at(rKindOn.name);
                REQUIRE(deepRep.results.size() == 1);
                CHECK(deepRep.results[0].status == CheckStatus::Pass);
                ++totalProvenCrossChecked;
            }
            if (rBmcOn.status == CheckStatus::Fail) {
                CHECK(rKindOn.status == CheckStatus::Fail);
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rKindOn.cex.has_value());
                CHECK(rBmcOn.cex->failCycle == rKindOn.cex->failCycle);
            }
            if (rBmcOn.status == CheckStatus::Covered) {
                CHECK(rKindOn.status == CheckStatus::Covered);
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rKindOn.cex.has_value());
                CHECK(rBmcOn.cex->failCycle == rKindOn.cex->failCycle);
            }

            // 4. Independent Z3-free concrete replay of BOTH COI-lifted and unpruned traces.
            const Property* prop = findPropertyByName(ts, rBmcOn.name);
            REQUIRE(prop != nullptr);

            if (rBmcOn.status == CheckStatus::Fail) {
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rBmcOff.cex.has_value());
                std::string errOn =
                    validator.validate(*rBmcOn.cex, *prop, TraceValidator::TraceKind::AssertFail);
                INFO("COI-lifted CEX error: " << errOn);
                CHECK(errOn.empty());

                std::string errOff =
                    validator.validate(*rBmcOff.cex, *prop, TraceValidator::TraceKind::AssertFail);
                INFO("Unpruned CEX error: " << errOff);
                CHECK(errOff.empty());
                totalCexValidated += 2;
            } else if (rBmcOn.status == CheckStatus::Covered) {
                REQUIRE(rBmcOn.cex.has_value());
                REQUIRE(rBmcOff.cex.has_value());
                std::string errOn =
                    validator.validate(*rBmcOn.cex, *prop, TraceValidator::TraceKind::CoverHit);
                INFO("COI-lifted cover witness error: " << errOn);
                CHECK(errOn.empty());

                std::string errOff =
                    validator.validate(*rBmcOff.cex, *prop, TraceValidator::TraceKind::CoverHit);
                INFO("Unpruned cover witness error: " << errOff);
                CHECK(errOff.empty());
                totalCoversValidated += 2;
            }
        }
    }

    CHECK(totalPropsChecked >= 100);
    CHECK(totalCexValidated >= 40);
    CHECK(totalCoversValidated >= 20);
    CHECK(totalProvenCrossChecked >= 30);
    std::cout << "[AUDIT SUMMARY] designs=" << designs.size()
              << " props=" << totalPropsChecked
              << " cex_replayed=" << totalCexValidated
              << " covers_replayed=" << totalCoversValidated
              << " proven_deep_checked=" << totalProvenCrossChecked << '\n';
}

TEST_CASE("Verification audit: global assumption consistency and vacuity sweep across all designs",
          "[audit][vacuity]") {
    auto designs = collectAllDesigns();
    REQUIRE(designs.size() >= 40);

    // Only intentional negative-test designs may have inconsistent assumptions or vacuous asserts.
    const std::set<std::string> expectedUnsatAssumes = {
        "contradictory_assumes.sv",
        "delayed_assume_conflict.sv",
    };
    const std::set<std::string> expectedVacuousProps = {
        "contradictory_assumes.sv::p_bogus_claim",
        "delayed_assume_conflict.sv::p_never_reaches_5",
        "immediate_cover_and_vacuity.sv::p_blocked_mode3",
        "prover_parallel_simplepath_stress.sv::p_vacuous_dead",
        "uvlo_cover_vacuity.sv::p_vacuous_negative_vdd",
    };

    size_t totalVacuityWitnessesValidated = 0;

    for (const auto& svPath : designs) {
        const std::string tag = svPath.filename().string();
        INFO("Design: " << tag);

        FrontendOptions fopts;
        fopts.files = {svPath.string()};
        auto elab = elaborate(fopts);
        REQUIRE(elab.ok());

        TransitionSystem ts = convert(*elab.design, convertOptionsFor(svPath));
        TraceValidator validator(ts);

        // Depth 18 reaches 4-bit counter wrap (cycle 16) and DAC ramp > 1 V (cycle 10).
        VacuityReport vrep =
            VacuityChecker(ts).check({.depth = 18, .enableCoi = true});

        if (expectedUnsatAssumes.contains(tag)) {
            CHECK_FALSE(vrep.assumptionsConsistent);
        } else {
            INFO("Unexpected UNSAT assumptions in " << tag << " at cycle "
                                                    << vrep.assumeConflictCycle.value_or(0));
            CHECK(vrep.assumptionsConsistent);
        }

        for (const auto& pv : vrep.properties) {
            std::string key = tag + "::" + pv.name;
            if (pv.triggered) {
                REQUIRE(pv.witness.has_value());
                const Property* prop = findPropertyByName(ts, pv.name);
                REQUIRE(prop != nullptr);
                std::string err = validator.validate(*pv.witness, *prop,
                                                     TraceValidator::TraceKind::TriggerWitness);
                INFO("Vacuity witness error for " << key << ": " << err);
                CHECK(err.empty());
                ++totalVacuityWitnessesValidated;
            } else {
                INFO("Vacuous assertion found: " << key);
                CHECK(expectedVacuousProps.contains(key));
            }
        }
    }

    CHECK(totalVacuityWitnessesValidated >= 50);
    std::cout << "[VACUITY AUDIT SUMMARY] trigger_witnesses_replayed="
              << totalVacuityWitnessesValidated << '\n';
}
