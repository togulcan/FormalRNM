// SPDX-License-Identifier: MIT
// Comprehensive unit tests for the Z3-backed Bounded Model Checker (QF_BV + QF_LRA).
// Builds ir::TransitionSystem directly so the prover/disprover can be heavily
// tested and TDD'd completely independently of slang conversion.

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

#if defined(__SANITIZE_ADDRESS__)
#define FORMALRNM_ASAN_ENABLED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FORMALRNM_ASAN_ENABLED 1
#else
#define FORMALRNM_ASAN_ENABLED 0
#endif
#else
#define FORMALRNM_ASAN_ENABLED 0
#endif

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

const PropertyResult* findResult(const CheckReport& report, const std::string& name) {
    for (const auto& r : report.results) {
        if (r.name == name)
            return &r;
    }
    return nullptr;
}

} // namespace

// ===========================================================================
// 1. Bit-Vector (QF_BV) combinational & arithmetic prover/disprover tests
// ===========================================================================

TEST_CASE("BMC checks combinational BitVec invariants and violations", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "bv_comb";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input, .isTopPort = true});
    auto x = ts.ref(idX);

    // x + 0 == x  -> PASS
    auto addZero = mkExpr(Op::Add, Sort::bv(4), {x, mkBV(0, 4)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_add_identity",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {addZero, x}),
        .enable = mkTrue(),
    });

    // x != 4'd7 -> FAIL at cycle 0
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_never_seven",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {x, mkBV(7, 4)}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 3});
    CHECK_FALSE(report.allPassed());

    auto* rPass = findResult(report, "p_add_identity");
    auto* rFail = findResult(report, "p_never_seven");
    REQUIRE(rPass != nullptr);
    REQUIRE(rFail != nullptr);

    CHECK(rPass->status == CheckStatus::Pass);
    CHECK_FALSE(rPass->cex.has_value());

    CHECK(rFail->status == CheckStatus::Fail);
    REQUIRE(rFail->cex.has_value());
    CHECK(rFail->cex->failCycle == 0);
    REQUIRE(rFail->cex->cycles.size() == 1);
    REQUIRE(rFail->cex->cycles[0].values.size() > idX);
    CHECK(rFail->cex->cycles[0].values[idX].asUint64() == 7);
}

TEST_CASE("BMC verifies bitwise, unary, reduction, and De Morgan laws", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "bv_bitwise";

    auto idA = ts.addSignal({.name = "a", .sort = Sort::bv(8), .kind = SignalKind::Input});
    auto idB = ts.addSignal({.name = "b", .sort = Sort::bv(8), .kind = SignalKind::Input});
    auto a = ts.ref(idA);
    auto b = ts.ref(idB);

    // De Morgan: ~(a & b) == (~a | ~b)  [PASS]
    auto lhs = mkExpr(Op::BitNot, Sort::bv(8), {mkExpr(Op::BitAnd, Sort::bv(8), {a, b})});
    auto rhs = mkExpr(Op::BitOr, Sort::bv(8),
                      {mkExpr(Op::BitNot, Sort::bv(8), {a}), mkExpr(Op::BitNot, Sort::bv(8), {b})});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_demorgan",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {lhs, rhs}),
        .enable = mkTrue(),
    });

    // Two's complement: -a == (~a + 1)  [PASS]
    auto negA = mkExpr(Op::Neg, Sort::bv(8), {a});
    auto invPlus1 = mkExpr(Op::Add, Sort::bv(8), {mkExpr(Op::BitNot, Sort::bv(8), {a}), mkBV(1, 8)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_twos_complement",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {negA, invPlus1}),
        .enable = mkTrue(),
    });

    // Reduction operators: (&a) -> (|a), and (^a) == 0 when a == 8'b1100_0011  [PASS]
    auto redAnd = mkExpr(Op::RedAnd, Sort::boolean(), {a});
    auto redOr = mkExpr(Op::RedOr, Sort::boolean(), {a});
    auto redXor = mkExpr(Op::RedXor, Sort::boolean(), {a});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_red_and_implies_or",
        .cond = mkImplies(redAnd, redOr),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_red_xor_even_parity",
        .cond = mkImplies(mkExpr(Op::Eq, Sort::boolean(), {a, mkBV(0b11000011, 8)}),
                          mkNot(redXor)),
        .enable = mkTrue(),
    });

    // False claim: (a ^ b) == (a | b)  [FAIL when a & b != 0]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_xor_eq_or_false",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::BitXor, Sort::bv(8), {a, b}),
                        mkExpr(Op::BitOr, Sort::bv(8), {a, b})}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_demorgan")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_twos_complement")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_red_and_implies_or")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_red_xor_even_parity")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_xor_eq_or_false")->status == CheckStatus::Fail);
}

TEST_CASE("BMC catches BitVec overflow wrap-around and verifies mul/div/mod", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "bv_arith";

    auto idA = ts.addSignal({.name = "a", .sort = Sort::bv(4), .kind = SignalKind::Input});
    auto idB = ts.addSignal({.name = "b", .sort = Sort::bv(4), .kind = SignalKind::Input});
    auto a = ts.ref(idA);
    auto b = ts.ref(idB);

    // Modular identity: ((a + b) - b) == a  [PASS]
    auto sum = mkExpr(Op::Add, Sort::bv(4), {a, b});
    auto diff = mkExpr(Op::Sub, Sort::bv(4), {sum, b});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_add_sub_cancel",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {diff, a}),
        .enable = mkTrue(),
    });

    // Overflow bug: a + 1 > a fails when a == 15 (wraps to 0)  [FAIL]
    auto plus1 = mkExpr(Op::Add, Sort::bv(4), {a, mkBV(1, 4)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_no_overflow_bug",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {plus1, a}),
        .enable = mkTrue(),
    });

    // Euclidean division for nonzero divisor: (a / 3) * 3 + (a % 3) == a  [PASS]
    auto three = mkBV(3, 4);
    auto q = mkExpr(Op::Div, Sort::bv(4), {a, three});
    auto r = mkExpr(Op::Mod, Sort::bv(4), {a, three});
    auto recon = mkExpr(Op::Add, Sort::bv(4), {mkExpr(Op::Mul, Sort::bv(4), {q, three}), r});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_div_mod_identity",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {recon, a}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_add_sub_cancel")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_div_mod_identity")->status == CheckStatus::Pass);

    auto* rOv = findResult(report, "p_no_overflow_bug");
    REQUIRE(rOv != nullptr);
    CHECK(rOv->status == CheckStatus::Fail);
    REQUIRE(rOv->cex.has_value());
    CHECK(rOv->cex->cycles[0].values[idA].asUint64() == 15);
}

TEST_CASE("BMC verifies shifts (Shl, LShr, AShr) and structural ops (Extract, Concat, ZExt, SExt)",
          "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "bv_struct";

    auto idU = ts.addSignal({.name = "u", .sort = Sort::bv(8, false), .kind = SignalKind::Input});
    auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto u = ts.ref(idU);
    auto s = ts.ref(idS);

    // Concat + Extract round-trip: {u[3:0], u[7:4]}[7:4] == u[3:0]  [PASS]
    auto lo = mkExtract(u, 3, 0);
    auto hi = mkExtract(u, 7, 4);
    auto swapped = mkExpr(Op::Concat, Sort::bv(8), {lo, hi});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_concat_extract",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {mkExtract(swapped, 7, 4), lo}),
        .enable = mkTrue(),
    });

    // Logical shift right vs left: (u << 4) >> 4 == {4'b0, u[3:0]}  [PASS]
    auto shl4 = mkExpr(Op::Shl, Sort::bv(8), {u, mkBV(4, 8)});
    auto lshr4 = mkExpr(Op::LShr, Sort::bv(8), {shl4, mkBV(4, 8)});
    auto zextLo = mkExpr(Op::ZExt, Sort::bv(8), {lo});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_shl_lshr_zext",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {lshr4, zextLo}),
        .enable = mkTrue(),
    });

    // Arithmetic right shift preserves sign: sbv4(-4) >>> 1 == sbv4(-2)  [PASS]
    auto ashrNeg = mkExpr(Op::AShr, Sort::bv(4, true), {mkBV(0b1100, 4, true), mkBV(1, 4, true)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_ashr_neg",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ashrNeg, mkBV(0b1110, 4, true)}),
        .enable = mkTrue(),
    });

    // Sign-extension vs zero-extension agree ONLY for non-negative values:
    // SExt<8>(s) == ZExt<8>(s)  [FAIL when s < 0]
    auto sext8 = mkExpr(Op::SExt, Sort::bv(8, true), {s});
    auto zext8 = mkExpr(Op::ZExt, Sort::bv(8, false), {s});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_sext_preserves_sign",
        .cond = mkImplies(mkExpr(Op::Lt, Sort::boolean(), {s, mkBV(0, 4, true)}),
                          mkExpr(Op::Lt, Sort::boolean(), {sext8, mkBV(0, 8, true)})),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_sext_eq_zext_false",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {sext8, zext8}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(findResult(report, "p_concat_extract")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_shl_lshr_zext")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_ashr_neg")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_sext_preserves_sign")->status == CheckStatus::Pass);
    CHECK(findResult(report, "p_sext_eq_zext_false")->status == CheckStatus::Fail);
}

TEST_CASE("BMC unrolls sequential BitVec counter and finds shortest failure cycle", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "counter";

    // cnt starts at 0, increments by 1 every cycle.
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    // Assert cnt < 4 (holds for cycles 0,1,2,3; fails at cycles 4,5,6,...).
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_lt_4",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(4, 4)}),
        .enable = mkTrue(),
    });

    SECTION("depth 4 passes (cycles 0..3)") {
        auto report = check(ts, {.depth = 4});
        REQUIRE(report.results.size() == 1);
        CHECK(report.results[0].status == CheckStatus::Pass);
        CHECK(report.allPassed());
    }

    SECTION("depth 10 must report the earliest failure at exact cycle 4") {
        auto report = check(ts, {.depth = 10});
        REQUIRE(report.results.size() == 1);
        CHECK(report.results[0].status == CheckStatus::Fail);
        REQUIRE(report.results[0].cex.has_value());
        CHECK(report.results[0].cex->failCycle == 4);
        REQUIRE(report.results[0].cex->cycles.size() == 5);
        for (uint32_t k = 0; k <= 4; ++k) {
            CHECK(report.results[0].cex->cycles[k].cycle == k);
            CHECK(report.results[0].cex->cycles[k].values[idCnt].asUint64() == k);
        }
    }
}

TEST_CASE("BMC respects signed vs unsigned BitVec comparisons", "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "signed_cmp";

    auto sNegOne = mkBV(0b1111, 4, /*isSigned=*/true);
    auto sZero = mkBV(0, 4, /*isSigned=*/true);
    auto uFifteen = mkBV(0b1111, 4, /*isSigned=*/false);
    auto uZero = mkBV(0, 4, /*isSigned=*/false);

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_signed_lt",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {sNegOne, sZero}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_unsigned_gt",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {uFifteen, uZero}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    CHECK(report.allPassed());
}

// ===========================================================================
// 2. Exact Mathematical Real (QF_LRA) prover/disprover tests
// ===========================================================================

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

// ===========================================================================
// 3. Mixed-domain bridges ($itor, $rtoi, rounding)
// ===========================================================================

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

// ===========================================================================
// 4. Transition system semantics, DAG memoization & solver isolation
// ===========================================================================

TEST_CASE("BMC treats null State::init as unconstrained and null State::next as hold", "[bmc]") {
    TransitionSystem ts;
    ts.top = "init_and_hold";

    // Unconstrained initial state holding its value across cycles.
    auto idFree = ts.addSignal({.name = "free_reg", .sort = Sort::bv(4), .kind = SignalKind::State});
    // init == nullptr (free at cycle 0), next == nullptr (implicit hold)

    // Initialized state holding value 4'd9 across cycles.
    auto idFixed = ts.addSignal({.name = "fixed_reg", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[idFixed].init = mkBV(9, 4);
    // next == nullptr (implicit hold)

    // fixed_reg == 9 always HOLDS.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_fixed_holds",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idFixed), mkBV(9, 4)}),
        .enable = mkTrue(),
    });

    // free_reg == 0 MUST FAIL at cycle 0 (prover must not secretly zero-initialize!).
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_free_not_zero_init",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idFree), mkBV(0, 4)}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 4});
    CHECK(findResult(report, "p_fixed_holds")->status == CheckStatus::Pass);
    auto* rFree = findResult(report, "p_free_not_zero_init");
    REQUIRE(rFree != nullptr);
    CHECK(rFree->status == CheckStatus::Fail);
    REQUIRE(rFree->cex.has_value());
    CHECK(rFree->cex->failCycle == 0);
}

TEST_CASE("BMC resolves wires regardless of declaration order in TransitionSystem", "[bmc]") {
    TransitionSystem ts;
    ts.top = "reverse_wires";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    // Declare w3 BEFORE w2 BEFORE w1 (reverse topological order).
    auto idW3 = ts.addSignal({.name = "w3", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idW2 = ts.addSignal({.name = "w2", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idW1 = ts.addSignal({.name = "w1", .sort = Sort::real(), .kind = SignalKind::Wire});

    ts.signals[idW1].def = mkExpr(Op::Add, Sort::real(), {ts.ref(idX), mkReal("1.0")});
    ts.signals[idW2].def = mkExpr(Op::Mul, Sort::real(), {ts.ref(idW1), mkReal("2.0")});
    ts.signals[idW3].def = mkExpr(Op::Sub, Sort::real(), {ts.ref(idW2), mkReal("2.0")});

    // w3 == 2 * (x + 1) - 2 == 2 * x  [PASS]
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_wire_chain",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {ts.ref(idW3), mkExpr(Op::Mul, Sort::real(), {ts.ref(idX), mkReal("2.0")})}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 2});
    CHECK(report.allPassed());
}

TEST_CASE("BMC memoizes shared expression DAGs without exponential blowup", "[bmc][perf]") {
    TransitionSystem ts;
    ts.top = "diamond_dag";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idC = ts.addSignal({.name = "c", .sort = Sort::boolean(), .kind = SignalKind::Input});

    // 24-level diamond DAG: naive tree expansion has 2^24 (~16.7M) nodes;
    // with per-cycle memoization, only 24 Z3 nodes are built.
    ExprPtr cur = ts.ref(idX);
    for (int i = 0; i < 24; ++i) {
        auto step = mkExpr(Op::Add, Sort::real(), {cur, mkReal("1.0")});
        // Wrap in Ite(c, step, step) with two distinct wrapper nodes sharing `cur`.
        auto brT = mkExpr(Op::Add, Sort::real(), {cur, mkReal("1.0")});
        auto brF = mkExpr(Op::Sub, Sort::real(), {step, mkReal("0.0")});
        cur = mkIte(ts.ref(idC), brT, brF);
    }

    auto idOut = ts.addSignal({.name = "out", .sort = Sort::real(), .kind = SignalKind::Wire, .def = cur});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_dag_sum_24",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {ts.ref(idOut), mkExpr(Op::Add, Sort::real(), {ts.ref(idX), mkReal("24.0")})}),
        .enable = mkTrue(),
    });

    auto report = check(ts, {.depth = 1});
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].status == CheckStatus::Pass);
}

TEST_CASE("BMC isolates multiple properties and handles vacuous assumptions cleanly", "[bmc]") {
    SECTION("failing property does not pollute subsequent passing property") {
        TransitionSystem ts;
        ts.top = "isolation";
        auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});

        // Order: FAIL -> PASS -> FAIL -> PASS
        ts.properties.push_back({.kind = Property::Kind::Assert, .name = "p1_fail", .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), mkBV(0, 4)}), .enable = mkTrue()});
        ts.properties.push_back({.kind = Property::Kind::Assert, .name = "p2_pass", .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), ts.ref(idX)}), .enable = mkTrue()});
        ts.properties.push_back({.kind = Property::Kind::Assert, .name = "p3_fail", .cond = mkFalse(), .enable = mkTrue()});
        ts.properties.push_back({.kind = Property::Kind::Assert, .name = "p4_pass", .cond = mkTrue(), .enable = mkTrue()});

        auto report = check(ts, {.depth = 3});
        CHECK(findResult(report, "p1_fail")->status == CheckStatus::Fail);
        CHECK(findResult(report, "p2_pass")->status == CheckStatus::Pass);
        CHECK(findResult(report, "p3_fail")->status == CheckStatus::Fail);
        CHECK(findResult(report, "p4_pass")->status == CheckStatus::Pass);
    }

    SECTION("contradictory assumptions make assertions vacuously UNSAT (Pass)") {
        TransitionSystem ts;
        ts.top = "vacuous";
        auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_impossible",
            .cond = mkAnd(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idV), mkReal("2.0")}),
                          mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.0")})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_vacuous",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });

        auto report = check(ts, {.depth = 2});
        CHECK(report.allPassed());
    }

    SECTION("zero assertions reports empty passing report") {
        TransitionSystem ts;
        ts.top = "no_asserts";
        auto report = check(ts, {.depth = 3});
        CHECK(report.results.empty());
        CHECK(report.allPassed());
    }
}

TEST_CASE("BMC honors property filter and enable conditions", "[bmc]") {
    TransitionSystem ts;
    ts.top = "filter_test";

    auto idEn = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});

    // Always disabled failing assertion -> must PASS because enable == 0.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_disabled",
        .cond = mkFalse(),
        .enable = mkFalse(),
    });
    // Failing assertion when enabled.
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_fails",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), mkBV(0, 4)}),
        .enable = ts.ref(idEn),
    });

    auto filtered = check(ts, {.depth = 2, .property = "p_disabled"});
    REQUIRE(filtered.results.size() == 1);
    CHECK(filtered.results[0].name == "p_disabled");
    CHECK(filtered.results[0].status == CheckStatus::Pass);
    CHECK(filtered.allPassed());
}

// ===========================================================================
// 5. TraceValue, formatReport, and formatTrace
// ===========================================================================

TEST_CASE("TraceValue represents typed BitVec and Real values", "[bmc][trace]") {
    auto b = TraceValue::bv("1010");
    CHECK(b.isBV());
    CHECK_FALSE(b.isReal());
    CHECK(b.str() == "4'b1010");
    CHECK(b.asUint64() == 10);

    auto r = TraceValue::real("121/50", 2.42);
    CHECK(r.isReal());
    CHECK_FALSE(r.isBV());
    CHECK(r.str() == "2.42");
    CHECK(r.rational == "121/50");
    CHECK(r.approx == 2.42);
    CHECK_FALSE(r.asUint64().has_value());
}

TEST_CASE("TraceValue prints reals as exact decimals or as a fraction", "[bmc][trace]") {
    auto str = [](const char* exact, double approx) {
        return TraceValue::real(exact, approx).str();
    };
    CHECK(str("5/2", 2.5) == "2.5");
    CHECK(str("29/20", 1.45) == "1.45");
    CHECK(str("-1/20", -0.05) == "-0.05");
    CHECK(str("-7/4", -1.75) == "-1.75");
    CHECK(str("1001/10", 100.1) == "100.1");
    CHECK(str("1/1000000000000", 1e-12) == "0.000000000001"); // 12 decimals
    CHECK(str("123456789012345678901234567890/4", 3.08641972530864e28) ==
          "30864197253086419725308641972.5");
    // Integers and text that is already decimal stay as they are.
    CHECK(str("0", 0.0) == "0");
    CHECK(str("-3", -3.0) == "-3");
    CHECK(str("2.50", 2.5) == "2.50");
    // Never rounded silently.
    CHECK(str("1/3", 1.0 / 3) == "1/3 (~0.333333)");
    CHECK(str("-22/7", -22.0 / 7) == "-22/7 (~-3.14286)");
    CHECK(str("1/8192", 1.0 / 8192) == "1/8192 (~0.00012207)"); // 13 decimals
    CHECK(str("1/18446744073709551616", 0x1p-64) == "1/18446744073709551616 (~5.42101e-20)");
}

TEST_CASE("formatReport formats PASS and UNKNOWN statuses consistently", "[bmc][trace]") {
    TransitionSystem ts;
    ts.top = "fmt_rep";
    CheckReport rep;
    rep.depth = 10;
    rep.results = {
        {.name = "p_ok", .location = "dut.sv:10", .status = CheckStatus::Pass},
        {.name = "p_unk", .location = "dut.sv:20", .status = CheckStatus::Unknown, .detail = "timeout"},
    };
    auto out = formatReport(ts, rep);
    CHECK(out.find("[PASS] p_ok (dut.sv:10)") != std::string::npos);
    CHECK(out.find("[UNKNOWN] p_unk (dut.sv:20) — timeout") != std::string::npos);
}

TEST_CASE("formatTrace renders cycle table and filters monitor signals", "[bmc]") {
    TransitionSystem ts;
    ts.top = "trace_fmt";
    ts.addSignal({.name = "vdd", .sort = Sort::real(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "rst_n", .sort = Sort::boolean(), .kind = SignalKind::Input, .isTopPort = true});
    ts.addSignal({.name = "__mon_0", .sort = Sort::boolean(), .kind = SignalKind::State, .isMonitor = true});

    Counterexample cex;
    cex.failCycle = 1;
    cex.cycles = {
        {.cycle = 0, .values = {TraceValue::real("2.42", 2.42), TraceValue::bv("1"), TraceValue::bv("0")}},
        {.cycle = 1, .values = {TraceValue::real("2.42", 2.42), TraceValue::bv("1"), TraceValue::bv("1")}},
    };

    auto hidden = formatTrace(ts, cex, /*includeMonitors=*/false);
    CHECK(hidden.find("vdd") != std::string::npos);
    CHECK(hidden.find("2.42") != std::string::npos);
    CHECK(hidden.find("__mon_0") == std::string::npos);

    auto shown = formatTrace(ts, cex, /*includeMonitors=*/true);
    CHECK(shown.find("__mon_0") != std::string::npos);

    // Direct ReportFormatter usage matches free-function wrappers.
    ReportFormatter fmt(ts, /*includeMonitors=*/false);
    CHECK(fmt.formatTrace(cex) == hidden);
    CHECK(ReportFormatter(ts, /*includeMonitors=*/true).formatTrace(cex) == shown);
}

TEST_CASE("formatTrace omits the global clock and counts ticks in multi-clock mode", "[bmc]") {
    TransitionSystem ts;
    ts.top = "clk_fmt";
    ts.addSignal({.name = "clk", .sort = Sort::boolean(), .clockEdge = ClockEdge::Pos});
    ts.addSignal({.name = "v", .sort = Sort::real()});
    Counterexample cex;
    cex.cycles = {{.cycle = 0, .values = {TraceValue::bv("0"), TraceValue::real("5/2", 2.5)}}};

    CHECK(formatTrace(ts, cex) == "cycle | v  \n------+----\n0     | 2.5\n");

    ts.signals[0].clockEdge = ClockEdge::None;
    ts.eventDriven = true;
    CHECK(formatTrace(ts, cex) == "tick | clk  | v  \n-----+------+----\n0    | 1'b0 | 2.5\n");
}

TEST_CASE("ModelChecker::create dispatches polymorphic BmcEngine and KInductionEngine", "[bmc]") {
    TransitionSystem ts;
    ts.top = "poly_check";
    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_reflexive",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), ts.ref(idX)}),
        .enable = mkTrue(),
    });

    auto bmc = ModelChecker::create(Engine::Bmc);
    REQUIRE(bmc != nullptr);
    CHECK(bmc->engineKind() == Engine::Bmc);
    auto bmcRep = bmc->check(ts, {.depth = 3, .engine = Engine::Bmc});
    CHECK(bmcRep.allPassed());
    CHECK(bmcRep.engine == Engine::Bmc);

    auto kind = ModelChecker::create(Engine::KInduction);
    REQUIRE(kind != nullptr);
    CHECK(kind->engineKind() == Engine::KInduction);
    auto kindRep = kind->check(ts, {.depth = 3, .engine = Engine::KInduction});
    CHECK(kindRep.allProven());
    CHECK(kindRep.engine == Engine::KInduction);

    BmcEngine directBmc;
    CHECK(directBmc.check(ts, {.depth = 2}).allPassed());
    KInductionEngine directKind;
    CHECK(directKind.check(ts, {.depth = 2}).allProven());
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

TEST_CASE("KInductionEngine and CoiPruner handle depth=0 and empty TransitionSystem cleanly",
          "[bmc][kinduction][coi]") {
    TransitionSystem emptyTs;
    emptyTs.top = "empty_mod";
    auto emptyCoi = CoiPruner(emptyTs).prune({});
    CHECK(emptyCoi.pruned.signals.empty());
    CHECK(emptyCoi.pruned.properties.empty());

    auto kEmpty = KInductionEngine().check(emptyTs, {.depth = 0, .engine = Engine::KInduction});
    CHECK(kEmpty.results.empty());
    CHECK(kEmpty.allPassed());

    TransitionSystem ts;
    ts.top = "depth0_kind";
    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_id",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), ts.ref(idX)}),
        .enable = mkTrue(),
    });
    auto kZero = KInductionEngine().check(ts, {.depth = 0, .engine = Engine::KInduction});
    REQUIRE(kZero.results.size() == 1);
    CHECK(kZero.results[0].status == CheckStatus::Pass);
}

TEST_CASE("Solver rlimit returns CheckStatus::Unknown cleanly for BMC and k-Induction",
          "[bmc][limits]") {
    TransitionSystem ts;
    ts.top = "rlimit_test";
    auto idA = ts.addSignal({.name = "a", .sort = Sort::bv(32), .kind = SignalKind::Input});
    auto idB = ts.addSignal({.name = "b", .sort = Sort::bv(32), .kind = SignalKind::Input});
    auto idC = ts.addSignal({.name = "c", .sort = Sort::bv(32), .kind = SignalKind::Input});
    auto mul1 = mkExpr(Op::Mul, Sort::bv(32), {ts.ref(idA), ts.ref(idB)});
    auto mul2 = mkExpr(Op::Mul, Sort::bv(32), {mul1, ts.ref(idC)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_heavy",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {mul2, mkBV(0x1234567u, 32)}),
        .enable = mkTrue(),
    });

    for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
        auto rep = check(ts, {.depth = 4, .engine = eng, .checkVacuity = false, .rlimit = 1});
        REQUIRE(rep.results.size() == 1);
        CHECK(rep.results[0].status == CheckStatus::Unknown);
        CHECK_FALSE(rep.results[0].detail.empty());
        CHECK(rep.hasUnknown());
        CHECK_FALSE(rep.allPassed());
    }
}

TEST_CASE("Parallel property checking (jobs=4, jobs=0) matches serial (jobs=1) deterministically",
          "[bmc][parallel]") {
    TransitionSystem ts;
    ts.top = "parallel_multi_prop";
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_v",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idV), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("3.3")})),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_pass_bound",
        .cond = mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("3.3")}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_fail_at_3",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_hit_4",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(4, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_unreach",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idV), mkReal("5.0")}),
        .enable = mkTrue(),
    });

    for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
        auto r1 = check(ts, {.depth = 6, .engine = eng, .enableCoi = true, .jobs = 1});
        auto r4 = check(ts, {.depth = 6, .engine = eng, .enableCoi = true, .jobs = 4});
        auto rAuto = check(ts, {.depth = 6, .engine = eng, .enableCoi = true, .jobs = 0});

        REQUIRE(r4.results.size() == r1.results.size());
        REQUIRE(rAuto.results.size() == r1.results.size());
        CHECK(r4.warnings == r1.warnings);
        CHECK(rAuto.warnings == r1.warnings);
        for (size_t i = 0; i < r1.results.size(); ++i) {
            CHECK(r4.results[i].name == r1.results[i].name);
            CHECK(r4.results[i].status == r1.results[i].status);
            CHECK(rAuto.results[i].status == r1.results[i].status);
            if (r1.results[i].cex) {
                REQUIRE(r4.results[i].cex.has_value());
                CHECK(r4.results[i].cex->failCycle == r1.results[i].cex->failCycle);
            }
        }
    }
}

TEST_CASE("Z3TsEncoder handles wide 130-bit ConstBV constants across multiple 64-bit chunks",
          "[bmc][bv]") {
    TransitionSystem ts;
    ts.top = "wide130";
    std::vector<bool> bits130(130, false);
    bits130[0] = true;
    bits130[63] = true;
    bits130[64] = true;
    bits130[127] = true;
    bits130[129] = true;
    auto c130 = mkBV(bits130, false);

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_msb_chunk",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {mkExtract(c130, 129, 128), mkBV(0b10u, 2)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_mid_boundary",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {mkExtract(c130, 64, 63), mkBV(0b11u, 2)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_lsb",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {mkExtract(c130, 1, 0), mkBV(0b01u, 2)}),
        .enable = mkTrue(),
    });

    auto rep = check(ts, {.depth = 1});
    CHECK(rep.allPassed());
}

TEST_CASE("Formal SMT equivalence stress: IrSimplifier preserves bit-exact semantics on 34 adversarial cases",
          "[bmc][simplify][stress]") {
    TransitionSystem ts;
    ts.top = "simplifier_equiv_stress";

    auto idU4 = ts.addSignal({.name = "u4", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idV4 = ts.addSignal({.name = "v4", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idS4 = ts.addSignal({.name = "s4", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto idT4 = ts.addSignal({.name = "t4", .sort = Sort::bv(4, true), .kind = SignalKind::Input});
    auto idSh = ts.addSignal({.name = "sh", .sort = Sort::bv(4, false), .kind = SignalKind::Input});
    auto idC1 = ts.addSignal({.name = "c1", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idC2 = ts.addSignal({.name = "c2", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idR1 = ts.addSignal({.name = "r1", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idR2 = ts.addSignal({.name = "r2", .sort = Sort::real(), .kind = SignalKind::Input});

    auto u4 = ts.ref(idU4);
    auto v4 = ts.ref(idV4);
    auto s4 = ts.ref(idS4);
    auto t4 = ts.ref(idT4);
    auto sh = ts.ref(idSh);
    auto c1 = ts.ref(idC1);
    auto c2 = ts.ref(idC2);
    auto r1 = ts.ref(idR1);
    auto r2 = ts.ref(idR2);

    auto z32s = [](ExprPtr e) { return mkExpr(Op::ZExt, Sort::bv(32, true), {std::move(e)}); };
    auto z32u = [](ExprPtr e) { return mkExpr(Op::ZExt, Sort::bv(32, false), {std::move(e)}); };
    auto s32s = [](ExprPtr e) { return mkExpr(Op::SExt, Sort::bv(32, true), {std::move(e)}); };
    auto c32s = [](int64_t v) { return mkBV(static_cast<uint64_t>(v), 32, true); };

    std::vector<std::pair<std::string, ExprPtr>> cases = {
        {"narrow_add_zext",
         mkExpr(Op::ZExt, Sort::bv(4), {mkExpr(Op::Add, Sort::bv(32, true), {z32s(u4), c32s(1)})})},
        {"narrow_nested_mul_add",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkExpr(Op::Add, Sort::bv(32, true),
                        {z32s(u4), mkExpr(Op::Mul, Sort::bv(32, true), {z32s(v4), c32s(3)})})})},
        {"narrow_signed_sub",
         mkExpr(Op::SExt, Sort::bv(4, true),
                {mkExpr(Op::Sub, Sort::bv(32, true), {s32s(s4), s32s(t4)})})},
        {"extract_concat_sub",
         mkExtract(mkExpr(Op::Sub, Sort::bv(16),
                          {mkExpr(Op::Concat, Sort::bv(16), {mkBV(0xABCu, 12), u4}),
                           mkExpr(Op::ZExt, Sort::bv(16), {v4})}),
                   3, 0)},
        {"extract_upper_zext_zero", mkExtract(mkExpr(Op::ZExt, Sort::bv(8), {u4}), 7, 4)},
        {"extract_shl_no_shift_trunc",
         mkExtract(mkExpr(Op::Shl, Sort::bv(8),
                          {mkExpr(Op::ZExt, Sort::bv(8), {u4}),
                           mkExpr(Op::ZExt, Sort::bv(8), {sh})}),
                   3, 0)},
        {"cmp_zext_in_range_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(5)})},
        {"cmp_zext_oob_pos_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_zext_neg_const_lt", mkExpr(Op::Lt, Sort::boolean(), {z32s(u4), c32s(-1)})},
        {"cmp_zext_oob_eq", mkExpr(Op::Eq, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_zext_oob_ne", mkExpr(Op::Ne, Sort::boolean(), {z32s(u4), c32s(20)})},
        {"cmp_sext_in_range_neg_lt", mkExpr(Op::Lt, Sort::boolean(), {s32s(s4), c32s(-3)})},
        {"cmp_sext_oob_neg_lt", mkExpr(Op::Lt, Sort::boolean(), {s32s(s4), c32s(-20)})},
        {"cmp_sext_oob_pos_ge", mkExpr(Op::Ge, Sort::boolean(), {s32s(s4), c32s(15)})},
        {"cmp_both_zext_lt", mkExpr(Op::Lt, Sort::boolean(), {z32u(u4), z32u(v4)})},
        {"cmp_both_sext_le", mkExpr(Op::Le, Sort::boolean(), {s32s(s4), s32s(t4)})},
        {"sext_over_strict_zext",
         mkExpr(Op::SExt, Sort::bv(8, true), {mkExpr(Op::ZExt, Sort::bv(6, true), {u4})})},
        {"narrow_ite_arith",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkIte(c1, mkExpr(Op::Add, Sort::bv(32, true), {z32s(u4), c32s(7)}),
                       mkExpr(Op::Sub, Sort::bv(32, true), {z32s(v4), c32s(2)}))})},
        {"bv_identities",
         mkExpr(Op::BitOr, Sort::bv(4),
                {mkExpr(Op::BitXor, Sort::bv(4), {u4, u4}),
                 mkExpr(Op::BitAnd, Sort::bv(4), {v4, mkBV(0xFu, 4)})})},
        {"real_identities",
         mkExpr(Op::Add, Sort::real(),
                {mkExpr(Op::Mul, Sort::real(), {r1, mkReal("1.0")}),
                 mkExpr(Op::Sub, Sort::real(), {r2, r2})})},
        {"ite_inverted_cond", mkIte(mkNot(c1), u4, v4)},
        {"extract_bitand_concat",
         mkExpr(Op::ZExt, Sort::bv(4),
                {mkExpr(Op::BitAnd, Sort::bv(8),
                        {mkExpr(Op::Concat, Sort::bv(8), {u4, v4}), mkBV(0x0Fu, 8)})})},
        {"real_rat_div_add_fold",
         mkExpr(Op::Add, Sort::real(),
                {mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("100.0")}),
                 mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("50.0")})})},
        {"real_rat_exact_dec_add",
         mkExpr(Op::Add, Sort::real(), {mkReal("0.1"), mkReal("0.2")})},
        {"real_rat_neg_sub_mul",
         mkExpr(Op::Mul, Sort::real(),
                {mkExpr(Op::Neg, Sort::real(), {mkReal("3/4")}),
                 mkExpr(Op::Sub, Sort::real(), {mkReal("2.5"), mkReal("5.0")})})},
        {"real_rat_cmp_lt",
         mkExpr(Op::Lt, Sort::boolean(), {mkReal("-3/2"), mkReal("-1.25")})},
        {"real_rat_cmp_ge_eq",
         mkExpr(Op::Ge, Sort::boolean(), {mkReal("1/100"), mkReal("0.01")})},
        {"nested_ite_prune_real",
         mkExpr(Op::Ite, Sort::real(),
                {c1,
                 mkExpr(Op::Add, Sort::real(),
                        {r1, mkExpr(Op::Ite, Sort::real(),
                                    {c1, mkReal("1/100"),
                                     mkExpr(Op::Div, Sort::real(),
                                            {mkReal("1.0"), mkReal("0.0")})})}),
                 r1})},
        {"outer_or_guard_ite_prune",
         mkExpr(Op::Ite, Sort::real(),
                {mkExpr(Op::Ite, Sort::boolean(), {c1, mkTrue(), c2}),
                 mkExpr(Op::Ite, Sort::real(),
                        {c1, r1,
                         mkExpr(Op::Ite, Sort::real(),
                                {c2, r2,
                                 mkExpr(Op::Div, Sort::real(), {mkReal("1.0"), mkReal("0.0")})})}),
                 mkReal("0.0")})},
        {"accum_factor_real_add",
         mkExpr(Op::Ite, Sort::real(), {c1, mkExpr(Op::Add, Sort::real(), {r1, r2}), r1})},
        {"accum_factor_bv_sub",
         mkExpr(Op::Ite, Sort::bv(4), {c1, u4, mkExpr(Op::Sub, Sort::bv(4), {u4, v4})})},
#if !FORMALRNM_ASAN_ENABLED
        // Skipped under ASan/LSan: these two unsimplified 32-bit RealToInt cases emit 32-bit
        // `bv2int` (bit weight 2^31) and trigger the upstream Z3 4.16.0 leak in
        // `lp::dioph_eq::imp::undo_fixed_column` (fixed in Z3Prover/z3 PR #10199).
        // Re-enable once ConanCenter packages a Z3 release containing PR #10199.
        {"extract_rtoi32_to_8",
         mkExtract(mkExpr(Op::RealToIntTrunc, Sort::bv(32, true), {r1}), 7, 0)},
        {"narrow_r2i_round32_to_4",
         mkExpr(Op::ZExt, Sort::bv(4, false),
                {mkExpr(Op::RealToIntRound, Sort::bv(32, true), {r1})})},
#endif
    };

    IrSimplifier simplifier;
    for (const auto& [name, orig] : cases) {
        ExprPtr simp = simplifier.simplify(orig);
        REQUIRE(simp != nullptr);
        CHECK(simp->sort == orig->sort);
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "eq_" + name,
            .cond = mkExpr(Op::Eq, Sort::boolean(), {orig, simp}),
            .enable = mkTrue(),
        });
    }

    CHECK(validate(ts).empty());
    auto rep = check(ts, {.depth = 1, .engine = Engine::KInduction, .jobs = 4});
    REQUIRE(rep.results.size() == cases.size());
    for (const auto& r : rep.results) {
        INFO("Equivalence check: " << r.name);
        CHECK(r.status == CheckStatus::Proven);
    }
}

TEST_CASE("BMC handles unsigned AShr, wide shift amounts, and BV div/mod by zero soundly",
          "[bmc][bv]") {
    SECTION("unsigned AShr zero-fills and wide shift amounts saturate instead of wrapping") {
        TransitionSystem ts;
        ts.top = "shift_edges";

        auto idD = ts.addSignal({.name = "d", .sort = Sort::bv(8, false), .kind = SignalKind::Input});
        auto idSD =
            ts.addSignal({.name = "sd", .sort = Sort::bv(8, true), .kind = SignalKind::Input});
        auto idSh =
            ts.addSignal({.name = "sh", .sort = Sort::bv(32, false), .kind = SignalKind::Input});

        // Unsigned 8'h80 >>> 1 == 8'h40 (NOT 8'hC0).
        auto unsAshr = mkExpr(Op::AShr, Sort::bv(8, false), {mkBV(0x80, 8, false), mkBV(1, 32)});
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_uns_ashr_zero_fill",
            .cond = mkExpr(Op::Eq, Sort::boolean(), {unsAshr, mkBV(0x40, 8, false)}),
            .enable = mkTrue(),
        });

        // Signed 8'sh80 >>> 1 == 8'shC0.
        auto sgnAshr = mkExpr(Op::AShr, Sort::bv(8, true), {mkBV(0x80, 8, true), mkBV(1, 32)});
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_sgn_ashr_sign_fill",
            .cond = mkExpr(Op::Eq, Sort::boolean(), {sgnAshr, mkBV(0xC0, 8, true)}),
            .enable = mkTrue(),
        });

        // Wide shift amount: d >> 32'd256 == 0, d << 32'd256 == 0, sd >>> 32'd256 == sign-fill.
        auto sh256 = mkBV(256, 32, false);
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_lshr_wide_256",
            .cond = mkExpr(Op::Eq, Sort::boolean(),
                           {mkExpr(Op::LShr, Sort::bv(8, false), {ts.ref(idD), sh256}),
                            mkBV(0, 8, false)}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_shl_wide_256",
            .cond = mkExpr(Op::Eq, Sort::boolean(),
                           {mkExpr(Op::Shl, Sort::bv(8, false), {ts.ref(idD), sh256}),
                            mkBV(0, 8, false)}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_uns_ashr_wide_256",
            .cond = mkExpr(Op::Eq, Sort::boolean(),
                           {mkExpr(Op::AShr, Sort::bv(8, false), {ts.ref(idD), sh256}),
                            mkBV(0, 8, false)}),
            .enable = mkTrue(),
        });
        auto signFill = mkIte(mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idSD), mkBV(0, 8, true)}),
                              mkBV(0xFF, 8, true), mkBV(0x00, 8, true));
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_sgn_ashr_wide_256",
            .cond = mkExpr(Op::Eq, Sort::boolean(),
                           {mkExpr(Op::AShr, Sort::bv(8, true), {ts.ref(idSD), sh256}), signFill}),
            .enable = mkTrue(),
        });

        // Symbolic wide shift amount >= 8 must also yield 0 (not wrap mod 256).
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_sym_sh_ge_256",
            .cond = mkImplies(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idSh), mkBV(256, 32, false)}),
                              mkExpr(Op::Eq, Sort::boolean(),
                                     {mkExpr(Op::LShr, Sort::bv(8, false), {ts.ref(idD), ts.ref(idSh)}),
                                      mkBV(0, 8, false)})),
            .enable = mkTrue(),
        });

        auto rep = check(ts, {.depth = 1, .engine = Engine::KInduction});
        CHECK(rep.allProven());
    }

    SECTION("BV divide and modulo by zero are unconstrained (not Z3 fixed ~0 / dividend)") {
        TransitionSystem ts;
        ts.top = "div_mod_zero";

        auto idA = ts.addSignal({.name = "a", .sort = Sort::bv(8, false), .kind = SignalKind::Input});
        auto idB = ts.addSignal({.name = "b", .sort = Sort::bv(8, false), .kind = SignalKind::Input});
        auto idSA = ts.addSignal({.name = "sa", .sort = Sort::bv(8, true), .kind = SignalKind::Input});
        auto idSB = ts.addSignal({.name = "sb", .sort = Sort::bv(8, true), .kind = SignalKind::Input});

        auto uq = mkExpr(Op::Div, Sort::bv(8, false), {ts.ref(idA), ts.ref(idB)});
        auto ur = mkExpr(Op::Mod, Sort::bv(8, false), {ts.ref(idA), ts.ref(idB)});
        auto sq = mkExpr(Op::Div, Sort::bv(8, true), {ts.ref(idSA), ts.ref(idSB)});
        auto sr = mkExpr(Op::Mod, Sort::bv(8, true), {ts.ref(idSA), ts.ref(idSB)});

        // Under Z3's default totalization, b==0 => udiv(a,0)==8'hFF and urem(a,0)==a.
        // With unconstrained div/mod-by-zero, ALL FOUR fixed-value claims MUST FAIL!
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_udiv0_is_ff_fail",
            .cond = mkImplies(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idB), mkBV(0, 8)}),
                              mkExpr(Op::Eq, Sort::boolean(), {uq, mkBV(0xFF, 8)})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_udiv0_nonzero_fail",
            .cond = mkImplies(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idB), mkBV(0, 8)}),
                              mkExpr(Op::Ne, Sort::boolean(), {uq, mkBV(0, 8)})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_urem0_is_dividend_fail",
            .cond = mkImplies(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idB), mkBV(0, 8)}),
                              mkExpr(Op::Eq, Sort::boolean(), {ur, ts.ref(idA)})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_sdiv0_is_neg1_fail",
            .cond = mkImplies(
                mkAnd(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idSB), mkBV(0, 8, true)}),
                      mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idSA), mkBV(0, 8, true)})),
                mkExpr(Op::Eq, Sort::boolean(), {sq, mkBV(0xFF, 8, true)})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_srem0_is_dividend_fail",
            .cond = mkImplies(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idSB), mkBV(0, 8, true)}),
                              mkExpr(Op::Eq, Sort::boolean(), {sr, ts.ref(idSA)})),
            .enable = mkTrue(),
        });
        // Nonzero divisor still satisfies Euclidean identity!
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_udiv_nonzero_ok",
            .cond = mkImplies(
                mkExpr(Op::Ne, Sort::boolean(), {ts.ref(idB), mkBV(0, 8)}),
                mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::Add, Sort::bv(8),
                               {mkExpr(Op::Mul, Sort::bv(8), {uq, ts.ref(idB)}), ur}),
                        ts.ref(idA)})),
            .enable = mkTrue(),
        });

        auto rep = check(ts, {.depth = 1});
        CHECK(findResult(rep, "p_udiv0_is_ff_fail")->status == CheckStatus::Fail);
        CHECK(findResult(rep, "p_udiv0_nonzero_fail")->status == CheckStatus::Fail);
        CHECK(findResult(rep, "p_urem0_is_dividend_fail")->status == CheckStatus::Fail);
        CHECK(findResult(rep, "p_sdiv0_is_neg1_fail")->status == CheckStatus::Fail);
        CHECK(findResult(rep, "p_srem0_is_dividend_fail")->status == CheckStatus::Fail);
        CHECK(findResult(rep, "p_udiv_nonzero_ok")->status == CheckStatus::Pass);
    }
}

TEST_CASE("Unsatisfiable transition relation is reported as an error on all paths",
          "[bmc][kinduction]") {
    SECTION("combinational loop osc = ~osc with no assumptions") {
        TransitionSystem ts;
        ts.top = "comb_loop_ir";
        auto idOsc = ts.addSignal({.name = "osc", .sort = Sort::boolean(), .kind = SignalKind::Wire});
        ts.signals[idOsc].def = mkNot(ts.ref(idOsc));
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_false_claim",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });

        for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
            for (bool coi : {true, false}) {
                for (bool vac : {true, false}) {
                    auto rep = check(ts, {.depth = 4, .engine = eng, .enableCoi = coi,
                                          .checkVacuity = vac, .strictVacuity = false});
                    CHECK_FALSE(rep.transitionRelationConsistent);
                    CHECK(rep.trConflictCycle == 0);
                    CHECK_FALSE(rep.allPassed());
                    CHECK_FALSE(rep.allProven());
                    REQUIRE(rep.results.size() == 1);
                    CHECK(rep.results[0].status == CheckStatus::Unknown);
                    CHECK_FALSE(rep.warnings.empty());
                }
            }
        }
    }

    SECTION("delayed state-gated combinational loop osc = (cnt == 3) ? ~osc : 0") {
        TransitionSystem ts;
        ts.top = "delayed_loop_ir";
        auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
        ts.signals[idCnt].init = mkBV(0, 4);
        ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});
        auto idOsc = ts.addSignal({.name = "osc", .sort = Sort::boolean(), .kind = SignalKind::Wire});
        ts.signals[idOsc].def = mkIte(mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
                                      mkNot(ts.ref(idOsc)), mkFalse());
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_cnt_small",
            .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(10, 4)}),
            .enable = mkTrue(),
        });

        auto rep = check(ts, {.depth = 6, .engine = Engine::Bmc, .enableCoi = true});
        CHECK_FALSE(rep.transitionRelationConsistent);
        CHECK(rep.trConflictCycle == 3);
        CHECK_FALSE(rep.allPassed());
        REQUIRE(rep.results.size() == 1);
        CHECK(rep.results[0].status == CheckStatus::Unknown);
    }

    SECTION("real contradictory wire x = x + 1.0") {
        TransitionSystem ts;
        ts.top = "real_loop_ir";
        auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Wire});
        ts.signals[idX].def = mkExpr(Op::Add, Sort::real(), {ts.ref(idX), mkReal("1.0")});
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_any",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });

        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction});
        CHECK_FALSE(rep.transitionRelationConsistent);
        CHECK(rep.trConflictCycle == 0);
        CHECK_FALSE(rep.allPassed());
        CHECK(rep.results[0].status == CheckStatus::Unknown);
    }
}
