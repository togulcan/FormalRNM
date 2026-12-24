// SPDX-License-Identifier: MIT
// Unit tests for the encoding of bit-vector operators.

#include "bmc.hpp"
#include "ir.hpp"
#include "prover_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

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
