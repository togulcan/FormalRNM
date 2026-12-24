// SPDX-License-Identifier: MIT
// Unit tests for the encoding of reals and domain bridges.

#include "bmc.hpp"
#include "ir.hpp"
#include "prover_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

TEST_CASE("BMC uses exact rational Real arithmetic (no IEEE-754 rounding error)", "[bmc][real]") {
    TransitionSystem ts;
    ts.top = "exact_reals";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    auto x = ts.ref(idX);

    // 0.1 + 0.2 == 0.3  (exact in QF_LRA; fails in binary floating point!)  [PASS]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_decimal_exact",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::Add, Sort::real(), {mkReal("0.1"), mkReal("0.2")}),
                        mkReal("0.3")}),
        .enable = mkTrue(),
    });

    // 1/3 + 1/3 + 1/3 == 1  [PASS]
    auto third = mkReal("1/3");
    auto sumThirds =
        mkExpr(Op::Add, Sort::real(), {mkExpr(Op::Add, Sort::real(), {third, third}), third});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_rationals_exact",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {sumThirds, mkReal("1")}),
        .enable = mkTrue(),
    });

    // Dense reals: assume 0 < x < 1; x >= 0.0001 must FAIL (Z3 picks e.g. 1/20000)!
    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_open_unit",
        .cond = mkAnd(mkExpr(Op::Gt, Sort::boolean(), {x, mkReal("0")}),
                      mkExpr(Op::Lt, Sort::boolean(), {x, mkReal("1")})),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_strict_gt_zero",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {x, mkReal("0")}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_dense_real_counterexample",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {x, mkReal("0.0001")}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_decimal_exact")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_rationals_exact")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_strict_gt_zero")->status == CheckStatus::Pass);

    auto* rDense = findResult(report, "p_dense_real_counterexample");
    REQUIRE(rDense != nullptr);
    CHECK(rDense->status == CheckStatus::Fail);
    REQUIRE(rDense->cex.has_value());
    double witness = rDense->cex->cycles[0].values[idX].approx;
    CHECK(witness > 0.0);
    CHECK(witness < 0.0001);
}

TEST_CASE("BMC solves linear Real arithmetic with slew-rate dynamics", "[bmc][real]") {
    TransitionSystem ts;
    ts.top = "real_slew";

    auto idStep = ts.addSignal({.name = "step", .sort = Sort::real(), .kind = SignalKind::Input, .isTopPort = true});
    auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::State});

    // v[0] = 0.0; v[t+1] = v[t] + step[t]; assume 0.0 <= step <= 0.5
    ts.signals[idV].init = mkReal("0.0");
    ts.signals[idV].next = mkExpr(Op::Add, Sort::real(), {ts.ref(idV), ts.ref(idStep)});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_step_bounds",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idStep), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idStep), mkReal("0.5")})),
        .enable = mkTrue(),
    });

    // By cycle 3 (after 3 steps of <= 0.5), v <= 1.5 always holds.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_bounded_at_depth_4",
        .cond = mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("1.5")}),
        .enable = mkTrue(),
    });

    // Can v stay < 1.25? Fails at cycle 3 (since 3 * 0.5 = 1.5 >= 1.25).
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_below_1v25",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.25")}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 4});
    auto* rPass = findResult(report, "p_bounded_at_depth_4");
    auto* rFail = findResult(report, "p_below_1v25");
    REQUIRE(rPass != nullptr);
    REQUIRE(rFail != nullptr);

    CHECK(rPass->status == CheckStatus::Pass);
    CHECK(rFail->status == CheckStatus::Fail);
    REQUIRE(rFail->cex.has_value());
    CHECK(rFail->cex->failCycle == 3);
    CHECK(rFail->cex->cycles[3].values[idV].approx >= 1.25);
}

TEST_CASE("BMC solves mixed BitVec + Real domain bridge ($itor unsigned & signed)", "[bmc][mixed]") {
    TransitionSystem ts;
    ts.top = "mixed_dac";

    auto idCode = ts.addSignal({.name = "code", .sort = Sort::bv(4, false), .kind = SignalKind::Input, .isTopPort = true});
    auto idSCode = ts.addSignal({.name = "scode", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto idVout = ts.addSignal({.name = "vout", .sort = Sort::real(), .kind = SignalKind::Wire, .isTopPort = true});
    auto idVSigned = ts.addSignal({.name = "vsigned", .sort = Sort::real(), .kind = SignalKind::Wire});

    // vout = $itor(code) * 0.1 + 0.05
    auto codeReal = mkExpr(Op::IntToReal, Sort::real(), {ts.ref(idCode)});
    ts.signals[idVout].def = mkExpr(
        Op::Add, Sort::real(),
        {mkExpr(Op::Mul, Sort::real(), {codeReal, mkReal("0.1")}), mkReal("0.05")});

    // vsigned = $itor(scode)  (in [-8.0, +7.0])
    ts.signals[idVSigned].def = mkExpr(Op::IntToReal, Sort::real(), {ts.ref(idSCode)});

    // (vout > 1.0) -> (code >= 10)  [PASS]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_threshold_exact",
        .cond = mkImplies(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idVout), mkReal("1.0")}),
                          mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idCode), mkBV(10, 4)})),
        .enable = mkTrue(),
    });

    // (vout > 1.0) -> (code >= 11)  [FAIL when code == 10, vout == 1.05]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_threshold_off_by_one",
        .cond = mkImplies(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idVout), mkReal("1.0")}),
                          mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idCode), mkBV(11, 4)})),
        .enable = mkTrue(),
    });

    // Signed $itor bounds: -8.0 <= vsigned <= 7.0  [PASS]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_signed_itor_bounds",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idVSigned), mkReal("-8.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idVSigned), mkReal("7.0")})),
        .enable = mkTrue(),
    });

    // Signed $itor negative witness: vsigned >= -7.0  [FAIL when scode == -8]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_signed_itor_neg_witness",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idVSigned), mkReal("-7.0")}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_threshold_exact")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_signed_itor_bounds")->status == CheckStatus::Pass);

    auto* rOff = findResult(report, "p_threshold_off_by_one");
    REQUIRE(rOff != nullptr);
    CHECK(rOff->status == CheckStatus::Fail);
    REQUIRE(rOff->cex.has_value());
    CHECK(rOff->cex->cycles[0].values[idCode].asUint64() == 10);
    CHECK(std::abs(rOff->cex->cycles[0].values[idVout].approx - 1.05) < 1e-9);

    CHECK(findResult(report, "p_signed_itor_neg_witness")->status == CheckStatus::Fail);
}

TEST_CASE("BMC encodes $rtoi (truncate toward zero) and RealToIntRound (half away from zero)",
          "[bmc][mixed]") {
    TransitionSystem ts;
    ts.top = "real_to_int";

    // Positive truncation: $rtoi(2.9) == 2  [PASS], $rtoi(2.9) == 3  [FAIL]
    auto tPos = mkExpr(Op::RealToIntTrunc, Sort::bv(8, true), {mkReal("2.9")});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_trunc_pos",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {tPos, mkBV(2, 8, true)}),
        .enable = mkTrue(),
    });

    // Negative truncation TOWARD ZERO (NOT floor!): $rtoi(-2.9) == -2  [PASS], != -3  [FAIL]
    auto tNeg = mkExpr(Op::RealToIntTrunc, Sort::bv(8, true), {mkReal("-2.9")});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_trunc_neg_toward_zero",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {tNeg, mkBV(static_cast<uint64_t>(-2), 8, true)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_trunc_neg_is_not_floor",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {tNeg, mkBV(static_cast<uint64_t>(-3), 8, true)}),
        .enable = mkTrue(),
    });

    // Rounding half away from zero: round(2.5) == 3, round(-2.5) == -3, round(-2.4) == -2  [PASS]
    auto rPosHalf = mkExpr(Op::RealToIntRound, Sort::bv(8, true), {mkReal("2.5")});
    auto rNegHalf = mkExpr(Op::RealToIntRound, Sort::bv(8, true), {mkReal("-2.5")});
    auto rNegLow = mkExpr(Op::RealToIntRound, Sort::bv(8, true), {mkReal("-2.4")});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_round_half_away_from_zero",
        .cond = mkAnd(
            mkExpr(Op::Eq, Sort::boolean(), {rPosHalf, mkBV(3, 8, true)}),
            mkAnd(mkExpr(Op::Eq, Sort::boolean(),
                         {rNegHalf, mkBV(static_cast<uint64_t>(-3), 8, true)}),
                  mkExpr(Op::Eq, Sort::boolean(),
                         {rNegLow, mkBV(static_cast<uint64_t>(-2), 8, true)}))),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_trunc_pos")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_trunc_neg_toward_zero")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_trunc_neg_is_not_floor")->status == CheckStatus::Fail);
    CHECK(findResult(report, "p_round_half_away_from_zero")->status == CheckStatus::Pass);
}

TEST_CASE("BMC encodes >64-bit Real<->BV conversions and wide BitVec arithmetic accurately",
          "[bmc][mixed][wide]") {
#if FORMALRNM_ASAN_ENABLED
    // Skipped under ASan/LSan due to an upstream Z3 4.16.0 memory leak (fixed in
    // Z3Prover/z3 PR #10199): `lp::dioph_eq::imp::undo_fixed_column` stores an unused
    // `rational m_fixed_val` inside `lar_solver`'s region-backed trail stack, and
    // `trail_stack::~trail_stack()` frees the region without calling `undo()` or
    // `~undo_fixed_column()`. Any >= 32-bit `bv2int` (`smt::theory_bv::assert_bv2int_axiom`)
    // produces bit weights >= 2^31 whose heap-allocated `mpz_cell`s leak at solver teardown.
    // Re-enable once ConanCenter packages a Z3 release containing PR #10199.
    SKIP("Upstream Z3 4.16.0 leak in lp::dioph_eq::imp::undo_fixed_column on >=32-bit bv2int "
         "(fixed in Z3Prover/z3 PR #10199)");
#else
    TransitionSystem ts;
    ts.top = "wide_bv_real";

    // Exercises Z3TsEncoder::linearIntToBV's multi-chunk path (width >= 63) for 70-bit BV.
    auto rPosHalf = mkExpr(Op::RealToIntRound, Sort::bv(70, true), {mkReal("2.5")});
    auto rNegHalf = mkExpr(Op::RealToIntRound, Sort::bv(70, true), {mkReal("-2.5")});
    auto tNeg = mkExpr(Op::RealToIntTrunc, Sort::bv(70, true), {mkReal("-4.9")});
    auto rUns = mkExpr(Op::RealToIntRound, Sort::bv(70, false), {mkReal("1024.6")});

    // Helper for wide constant via Concat of 6-bit high + 64-bit low.
    auto mkS70 = [](bool neg, uint64_t lo) {
        uint64_t hi = neg ? 0x3Fu : 0x0u;
        return mkExpr(Op::Concat, Sort::bv(70, true), {mkBV(hi, 6, true), mkBV(lo, 64, false)});
    };
    auto mkU70 = [](uint64_t hi, uint64_t lo) {
        return mkExpr(Op::Concat, Sort::bv(70, false), {mkBV(hi, 6, false), mkBV(lo, 64, false)});
    };

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide70_round_pos_half",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {rPosHalf, mkS70(false, 3)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide70_round_neg_half",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {rNegHalf, mkS70(true, static_cast<uint64_t>(-3))}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide70_trunc_neg",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {tNeg, mkS70(true, static_cast<uint64_t>(-4))}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide70_round_unsigned",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {rUns, mkU70(0, 1025)}),
        .enable = mkTrue(),
    });

    // Round-trip IntToReal on 70-bit signed negative & positive values.
    auto backNeg = mkExpr(Op::IntToReal, Sort::real(), {rNegHalf});
    auto backUns = mkExpr(Op::IntToReal, Sort::real(), {rUns});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide70_int_to_real_roundtrip",
        .cond = mkAnd(mkExpr(Op::Eq, Sort::boolean(), {backNeg, mkReal("-3.0")}),
                      mkExpr(Op::Eq, Sort::boolean(), {backUns, mkReal("1025.0")})),
        .enable = mkTrue(),
    });

    // 80-bit unsigned wraparound: (2^80 - 1) + 1 == 0.
    auto allOnes80 = mkExpr(Op::Concat, Sort::bv(80, false),
                            {mkBV(0xFFFFu, 16, false), mkBV(~uint64_t{0}, 64, false)});
    auto one80 = mkExpr(Op::Concat, Sort::bv(80, false), {mkBV(0, 16, false), mkBV(1, 64, false)});
    auto zero80 = mkExpr(Op::Concat, Sort::bv(80, false), {mkBV(0, 16, false), mkBV(0, 64, false)});
    auto wrapped80 = mkExpr(Op::Add, Sort::bv(80, false), {allOnes80, one80});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide80_wrap_zero",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {wrapped80, zero80}),
        .enable = mkTrue(),
    });

    // Extract bits [79:64] of allOnes80 == 16'hFFFF.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wide80_extract_hi",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {mkExtract(allOnes80, 79, 64), mkBV(0xFFFFu, 16)}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    REQUIRE(report.results.size() == 7);
    for (const auto& r : report.results)
        CHECK(r.status == CheckStatus::Pass);
    CHECK(report.allPassed());
#endif
}
