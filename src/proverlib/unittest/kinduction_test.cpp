// SPDX-License-Identifier: MIT
// Comprehensive unit tests for the unbounded k-Induction model checking engine.

#include "bmc.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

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

TEST_CASE("k-Induction proves combinational invariants at k=0", "[kinduction]") {
    TransitionSystem ts;
    ts.top = "comb_inv";
    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idY = ts.addSignal({.name = "y", .sort = Sort::real(), .kind = SignalKind::Wire});
    ts.signals[idY].def = mkExpr(Op::Add, Sort::real(),
                                 {mkExpr(Op::Mul, Sort::real(), {ts.ref(idX), mkReal("0.25")}),
                                  mkExpr(Op::Mul, Sort::real(), {ts.ref(idX), mkReal("0.75")})});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_identity",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idY), ts.ref(idX)}),
        .enable = mkTrue(),
    });

    auto report = proveKInduction(ts, {.depth = 10});
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].status == CheckStatus::Proven);
    CHECK(report.results[0].inductionK == 0);
    CHECK(report.allProven());
    CHECK(report.allPassed());
}

TEST_CASE("k-Induction proves 1-inductive mixed-signal invariants unboundedly (k=1)",
          "[kinduction][real]") {
    TransitionSystem ts;
    ts.top = "conserved_reals";

    auto idD = ts.addSignal({.name = "delta", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idV1 = ts.addSignal({.name = "v1", .sort = Sort::real(), .kind = SignalKind::State});
    auto idV2 = ts.addSignal({.name = "v2", .sort = Sort::real(), .kind = SignalKind::State});
    ts.addSignal({.name = "dead_sig", .sort = Sort::bv(16), .kind = SignalKind::State});

    ts.signals[idV1].init = mkReal("1.0");
    ts.signals[idV2].init = mkReal("1.0");
    ts.signals[idV1].next = mkExpr(Op::Add, Sort::real(), {ts.ref(idV1), ts.ref(idD)});
    ts.signals[idV2].next = mkExpr(Op::Sub, Sort::real(), {ts.ref(idV2), ts.ref(idD)});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_conserved_sum",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::Add, Sort::real(), {ts.ref(idV1), ts.ref(idV2)}),
                        mkReal("2.0")}),
        .enable = mkTrue(),
    });

    for (bool coi : {true, false}) {
        DYNAMIC_SECTION("enableCoi=" << coi) {
            auto report = proveKInduction(ts, {.depth = 5, .enableCoi = coi});
            REQUIRE(report.results.size() == 1);
            CHECK(report.results[0].status == CheckStatus::Proven);
            CHECK(report.results[0].inductionK == 1);
            CHECK(report.allProven());

            auto formatted = formatReport(ts, report);
            CHECK(formatted.find("[PROVEN] p_conserved_sum (k=1)") != std::string::npos);
        }
    }
}

TEST_CASE("k-Induction proves genuine k=2 and k=3 multi-stage pipeline invariants",
          "[kinduction][bv]") {
    SECTION("k=2 pipeline") {
        TransitionSystem ts;
        ts.top = "pipe2";

        auto idS0 = ts.addSignal({.name = "s0", .sort = Sort::boolean(), .kind = SignalKind::State});
        auto idS1 = ts.addSignal({.name = "s1", .sort = Sort::boolean(), .kind = SignalKind::State});
        ts.signals[idS0].init = mkTrue();
        ts.signals[idS0].next = mkTrue();
        ts.signals[idS1].init = mkTrue();
        ts.signals[idS1].next = ts.ref(idS0);

        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_pipe2",
            .cond = ts.ref(idS1),
            .enable = mkTrue(),
        });

        auto bounded = proveKInduction(ts, {.depth = 2});
        CHECK(bounded.results[0].status == CheckStatus::Pass);
        CHECK_FALSE(bounded.allProven());

        auto proven = proveKInduction(ts, {.depth = 5});
        CHECK(proven.results[0].status == CheckStatus::Proven);
        CHECK(proven.results[0].inductionK == 2);
    }

    SECTION("k=3 pipeline") {
        TransitionSystem ts;
        ts.top = "pipe3";

        auto idS0 = ts.addSignal({.name = "s0", .sort = Sort::boolean(), .kind = SignalKind::State});
        auto idS1 = ts.addSignal({.name = "s1", .sort = Sort::boolean(), .kind = SignalKind::State});
        auto idS2 = ts.addSignal({.name = "s2", .sort = Sort::boolean(), .kind = SignalKind::State});
        ts.signals[idS0].init = mkTrue();
        ts.signals[idS0].next = mkTrue();
        ts.signals[idS1].init = mkTrue();
        ts.signals[idS1].next = ts.ref(idS0);
        ts.signals[idS2].init = mkTrue();
        ts.signals[idS2].next = ts.ref(idS1);

        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_pipe3",
            .cond = ts.ref(idS2),
            .enable = mkTrue(),
        });

        auto bounded = proveKInduction(ts, {.depth = 3});
        CHECK(bounded.results[0].status == CheckStatus::Pass);

        auto proven = proveKInduction(ts, {.depth = 6});
        CHECK(proven.results[0].status == CheckStatus::Proven);
        CHECK(proven.results[0].inductionK == 3);
    }
}

TEST_CASE("k-Induction enforces Assume invariants in inductive steps", "[kinduction][real]") {
    TransitionSystem ts;
    ts.top = "assume_ind";

    // x[0] = 0.0; x[t+1] = 0.5 * x[t] + u[t]
    // With assume(0.0 <= u <= 1.0): 0.0 <= x <= 2.0 is 1-inductive!
    auto idU = ts.addSignal({.name = "u", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::State});
    ts.signals[idX].init = mkReal("0.0");
    ts.signals[idX].next = mkExpr(
        Op::Add, Sort::real(),
        {mkExpr(Op::Mul, Sort::real(), {ts.ref(idX), mkReal("0.5")}), ts.ref(idU)});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_bounded",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idX), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idX), mkReal("2.0")})),
        .enable = mkTrue(),
    });

    // Without the assume, u is unconstrained so p_bounded fails at cycle 1!
    auto noAssume = proveKInduction(ts, {.depth = 4});
    CHECK(noAssume.results[0].status == CheckStatus::Fail);
    CHECK(noAssume.results[0].cex->failCycle == 1);

    // Adding assume(0 <= u <= 1) makes p_bounded 1-inductive (PROVEN at k=1)!
    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_u_bounds",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idU), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idU), mkReal("1.0")})),
        .enable = mkTrue(),
    });
    auto withAssume = proveKInduction(ts, {.depth = 4});
    CHECK(withAssume.results[0].status == CheckStatus::Proven);
    CHECK(withAssume.results[0].inductionK == 1);
}

TEST_CASE("k-Induction proves mixed BitVec + Real ($itor) closed-loop invariant",
          "[kinduction][mixed]") {
    TransitionSystem ts;
    ts.top = "mixed_loop";

    // Digital gain in [1..4] steps by +/-1 based on input `up`, driving vout = $itor(gain) * 0.25.
    auto idUp = ts.addSignal({.name = "up", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idGain = ts.addSignal({.name = "gain", .sort = Sort::bv(3), .kind = SignalKind::State});
    auto idVout = ts.addSignal({.name = "vout", .sort = Sort::real(), .kind = SignalKind::Wire});

    ts.signals[idGain].init = mkBV(2, 3);
    auto inc = mkIte(mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idGain), mkBV(4, 3)}),
                     mkExpr(Op::Add, Sort::bv(3), {ts.ref(idGain), mkBV(1, 3)}), mkBV(4, 3));
    auto dec = mkIte(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idGain), mkBV(1, 3)}),
                     mkExpr(Op::Sub, Sort::bv(3), {ts.ref(idGain), mkBV(1, 3)}), mkBV(1, 3));
    ts.signals[idGain].next = mkIte(ts.ref(idUp), inc, dec);

    ts.signals[idVout].def = mkExpr(
        Op::Mul, Sort::real(),
        {mkExpr(Op::IntToReal, Sort::real(), {ts.ref(idGain)}), mkReal("0.25")});

    // 0.25 <= vout <= 1.00 is 1-inductive across the BV <-> Real bridge!
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_vout_clamped",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idVout), mkReal("0.25")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idVout), mkReal("1.00")})),
        .enable = mkTrue(),
    });

    auto report = proveKInduction(ts, {.depth = 5});
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].status == CheckStatus::Proven);
    CHECK(report.results[0].inductionK == 1);
}

TEST_CASE("k-Induction handles mixed Proven + Fail multi-property reports and unreset bugs",
          "[kinduction]") {
    TransitionSystem ts;
    ts.top = "mixed_report";

    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    auto idFree = ts.addSignal({.name = "free_r", .sort = Sort::boolean(), .kind = SignalKind::State});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});
    // idFree has init == nullptr (unreset bug!)

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_tautology",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), ts.ref(idCnt)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_lt_4",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(4, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_unreset_bug",
        .cond = mkNot(ts.ref(idFree)),
        .enable = mkTrue(),
    });

    auto report = proveKInduction(ts, {.depth = 8});
    CHECK_FALSE(report.allPassed());
    CHECK_FALSE(report.allProven());

    auto* rTaut = findResult(report, "p_tautology");
    auto* rLt4 = findResult(report, "p_lt_4");
    auto* rFree = findResult(report, "p_unreset_bug");
    REQUIRE(rTaut != nullptr);
    REQUIRE(rLt4 != nullptr);
    REQUIRE(rFree != nullptr);

    CHECK(rTaut->status == CheckStatus::Proven);
    CHECK(rTaut->inductionK == 0);

    CHECK(rLt4->status == CheckStatus::Fail);
    REQUIRE(rLt4->cex.has_value());
    CHECK(rLt4->cex->failCycle == 4);

    CHECK(rFree->status == CheckStatus::Fail);
    REQUIRE(rFree->cex.has_value());
    CHECK(rFree->cex->failCycle == 0);
}

TEST_CASE("k-Induction cleanly returns bounded Pass on non-inductive reachable invariants",
          "[kinduction][bv]") {
    // Classic non-k-inductive finite-state machine:
    //   init: s = 0
    //   transitions:
    //     s == 0 -> 1
    //     s == 1 -> 0
    //     s == 2 -> (flag ? 3 : 2)   [unreachable self-looping state!]
    //     s == 3 -> 3
    // Property: s != 3 holds for ALL reachable states (always in {0, 1}),
    // yet for ANY k, the unconstrained inductive step can start at s=2,
    // self-loop for k cycles (flag=0), then step to s=3 (flag=1)!
    // Thus k-Induction MUST return bounded Pass (never Proven, never Fail).
    TransitionSystem ts;
    ts.top = "non_inductive_loop";

    auto idFlag = ts.addSignal({.name = "flag", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(2), .kind = SignalKind::State});
    ts.signals[idS].init = mkBV(0, 2);

    auto is0 = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(0, 2)});
    auto is1 = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(1, 2)});
    auto is2 = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(2, 2)});
    auto from2 = mkIte(ts.ref(idFlag), mkBV(3, 2), mkBV(2, 2));
    ts.signals[idS].next = mkIte(is0, mkBV(1, 2), mkIte(is1, mkBV(0, 2), mkIte(is2, from2, mkBV(3, 2))));

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_never_3",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {ts.ref(idS), mkBV(3, 2)}),
        .enable = mkTrue(),
    });

    // Without simple-path constraints, the unconstrained inductive step can self-loop at s=2
    // for k cycles then jump to s=3, so plain k-Induction returns bounded Pass.
    auto plainReport = proveKInduction(ts, {.depth = 8, .simplePath = false});
    REQUIRE(plainReport.results.size() == 1);
    CHECK(plainReport.results[0].status == CheckStatus::Pass);
    CHECK_FALSE(plainReport.results[0].inductionK.has_value());
    CHECK_FALSE(plainReport.results[0].cex.has_value());
    CHECK(plainReport.allPassed());
    CHECK_FALSE(plainReport.allProven());

    auto formatted = formatReport(ts, plainReport);
    CHECK(formatted.find("[PASS] p_never_3") != std::string::npos);
    CHECK(formatted.find("k-induction inconclusive up to k=7") != std::string::npos);

    // With simple-path state-distinctness constraints enabled (the default), the unreachable
    // self-loop at s=2 is blocked and k-Induction closes the proof unboundedly at k=2!
    auto spReport = proveKInduction(ts, {.depth = 8, .simplePath = true});
    REQUIRE(spReport.results.size() == 1);
    CHECK(spReport.results[0].status == CheckStatus::Proven);
    CHECK(spReport.results[0].inductionK == 2);
    CHECK(spReport.allProven());
    CHECK(spReport.allPassed());
}

TEST_CASE("Simple-path k-Induction closes 2-state unreachable cycles without breaking soundness",
          "[kinduction][bv]") {
    // 3-bit FSM:
    //   Reachable: 0 -> 1 -> 0
    //   Unreachable 2-cycle: 4 <-> 5, with 5 -> 6 (bad) when flag=1
    //   Bad state: 6 -> 6
    // Property: s != 6.
    // Plain k-Induction loops 4->5->4->5->...->6 forever (inconclusive).
    // Simple-path k-Induction closes at k=3 (since 4, 5, 6 can only form a 3-state simple path).
    TransitionSystem ts;
    ts.top = "unreachable_2cycle";
    auto idFlag = ts.addSignal({.name = "flag", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(3), .kind = SignalKind::State});
    ts.signals[idS].init = mkBV(0, 3);

    auto eq = [&](uint64_t v) { return mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(v, 3)}); };
    auto from5 = mkIte(ts.ref(idFlag), mkBV(6, 3), mkBV(4, 3));
    ts.signals[idS].next = mkIte(
        eq(0), mkBV(1, 3),
        mkIte(eq(1), mkBV(0, 3),
              mkIte(eq(4), mkBV(5, 3), mkIte(eq(5), from5, mkBV(6, 3)))));

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_never_6",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {ts.ref(idS), mkBV(6, 3)}),
        .enable = mkTrue(),
    });

    auto plain = proveKInduction(ts, {.depth = 8, .simplePath = false});
    CHECK(plain.results[0].status == CheckStatus::Pass);

    auto sp = proveKInduction(ts, {.depth = 8, .simplePath = true});
    CHECK(sp.results[0].status == CheckStatus::Proven);
    CHECK(sp.results[0].inductionK == 3);

    // Soundness check: if 1 can transition to 4 on `flag`, then 6 IS reachable at cycle 4
    // (0 -> 1 -> 4 -> 5 -> 6) and simple-path MUST still return Fail at cycle 4!
    auto from1 = mkIte(ts.ref(idFlag), mkBV(4, 3), mkBV(0, 3));
    ts.signals[idS].next = mkIte(
        eq(0), mkBV(1, 3),
        mkIte(eq(1), from1,
              mkIte(eq(4), mkBV(5, 3), mkIte(eq(5), from5, mkBV(6, 3)))));

    auto buggy = proveKInduction(ts, {.depth = 8, .simplePath = true});
    CHECK(buggy.results[0].status == CheckStatus::Fail);
    REQUIRE(buggy.results[0].cex.has_value());
    CHECK(buggy.results[0].cex->failCycle == 4);
}

TEST_CASE("Simple-path k-Induction stress: 4-state unreachable cycle and mixed Real+BV state",
          "[kinduction][real][stress]") {
    SECTION("4-state unreachable cycle closes at k=5 and still catches reachable cycle-6 bug") {
        // 4-bit FSM:
        //   Reachable: 0 -> 1 -> 0
        //   Unreachable 4-cycle: 4 -> 5 -> 6 -> 7 -> (flag ? 8 : 4), 8 -> 8
        TransitionSystem ts;
        ts.top = "unreachable_4cycle";
        auto idFlag = ts.addSignal({.name = "flag", .sort = Sort::boolean(), .kind = SignalKind::Input});
        auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(4), .kind = SignalKind::State});
        ts.signals[idS].init = mkBV(0, 4);

        auto eq = [&](uint64_t v) { return mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(v, 4)}); };
        auto from7 = mkIte(ts.ref(idFlag), mkBV(8, 4), mkBV(4, 4));
        ts.signals[idS].next = mkIte(
            eq(0), mkBV(1, 4),
            mkIte(eq(1), mkBV(0, 4),
                  mkIte(eq(4), mkBV(5, 4),
                        mkIte(eq(5), mkBV(6, 4),
                              mkIte(eq(6), mkBV(7, 4), mkIte(eq(7), from7, mkBV(8, 4)))))));

        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_never_8",
            .cond = mkExpr(Op::Ne, Sort::boolean(), {ts.ref(idS), mkBV(8, 4)}),
            .enable = mkTrue(),
        });

        auto plain = proveKInduction(ts, {.depth = 10, .simplePath = false});
        CHECK(plain.results[0].status == CheckStatus::Pass);

        auto sp = proveKInduction(ts, {.depth = 10, .simplePath = true});
        CHECK(sp.results[0].status == CheckStatus::Proven);
        CHECK(sp.results[0].inductionK == 5);

        // Connect 1 -> 4 on `flag` => 0->1->4->5->6->7->8 reaches bad state at cycle 6.
        auto from1 = mkIte(ts.ref(idFlag), mkBV(4, 4), mkBV(0, 4));
        ts.signals[idS].next = mkIte(
            eq(0), mkBV(1, 4),
            mkIte(eq(1), from1,
                  mkIte(eq(4), mkBV(5, 4),
                        mkIte(eq(5), mkBV(6, 4),
                              mkIte(eq(6), mkBV(7, 4), mkIte(eq(7), from7, mkBV(8, 4)))))));
        auto buggy = proveKInduction(ts, {.depth = 10, .simplePath = true});
        CHECK(buggy.results[0].status == CheckStatus::Fail);
        REQUIRE(buggy.results[0].cex.has_value());
        CHECK(buggy.results[0].cex->failCycle == 6);
    }

    SECTION("Heterogeneous Real + BV state vector under simple-path k-Induction") {
        TransitionSystem ts;
        ts.top = "mixed_real_bv_simplepath";
        auto idFlag = ts.addSignal({.name = "flag", .sort = Sort::boolean(), .kind = SignalKind::Input});
        auto idVin = ts.addSignal({.name = "vin", .sort = Sort::real(), .kind = SignalKind::Input});
        auto idS = ts.addSignal({.name = "s", .sort = Sort::bv(2), .kind = SignalKind::State});
        auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::State});

        ts.signals[idS].init = mkBV(0, 2);
        auto eq = [&](uint64_t v) { return mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idS), mkBV(v, 2)}); };
        ts.signals[idS].next = mkIte(
            eq(0), mkBV(1, 2),
            mkIte(eq(1), mkBV(0, 2),
                  mkIte(eq(2), mkIte(ts.ref(idFlag), mkBV(3, 2), mkBV(2, 2)), mkBV(3, 2))));

        // Case A: `v` holds its value while `s == 2` (so (s=2, v) repeats on the unreachable
        // self-loop even though the full state vector contains a Real signal).
        ts.signals[idV].init = mkReal("0.0");
        auto vNormal = mkExpr(
            Op::Add, Sort::real(),
            {mkExpr(Op::Mul, Sort::real(), {ts.ref(idV), mkReal("0.5")}), ts.ref(idVin)});
        ts.signals[idV].next = mkIte(eq(3), mkReal("10.0"), mkIte(eq(2), ts.ref(idV), vNormal));

        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_vin",
            .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idVin), mkReal("0.0")}),
                          mkExpr(Op::Le, Sort::boolean(), {ts.ref(idVin), mkReal("1.0")})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_mixed_safe",
            .cond = mkAnd(mkExpr(Op::Ne, Sort::boolean(), {ts.ref(idS), mkBV(3, 2)}),
                          mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idV), mkReal("0.0")}),
                                mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("2.0")}))),
            .enable = mkTrue(),
        });

        // Without simple-path, (s=2, v) self-loops forever and jumps to s=3.
        auto plain = proveKInduction(ts, {.depth = 6, .simplePath = false});
        CHECK(plain.results[0].status == CheckStatus::Pass);

        // With simple-path over the mixed (BV, Real) state vector, closes unboundedly at k=2!
        auto sp = proveKInduction(ts, {.depth = 6, .simplePath = true});
        CHECK(sp.results[0].status == CheckStatus::Proven);
        CHECK(sp.results[0].inductionK == 2);

        // Case B: If `v` drifts continuously under free `vin` while `s == 2`, (s=2, v_t) visits
        // infinitely many distinct real values so simple-path soundly stays bounded Pass.
        ts.signals[idV].next = mkIte(eq(3), mkReal("10.0"), vNormal);
        auto spDrift = proveKInduction(ts, {.depth = 6, .simplePath = true});
        CHECK(spDrift.results[0].status == CheckStatus::Pass);
    }
}

TEST_CASE("Parallel prover stress: 16 mixed properties repeated across 8 worker threads",
          "[kinduction][bmc][parallel][stress]") {
    TransitionSystem ts;
    ts.top = "parallel_16prop_stress";
    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_v_range",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idV), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idV), mkReal("3.3")})),
        .enable = mkTrue(),
    });

    // 16 mixed properties: 4 Proven, 4 Fail (different cycles), 4 Covered, 2 Unreachable, 2 Vacuous.
    for (int i = 0; i < 4; ++i) {
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_proven_" + std::to_string(i),
            .cond = mkExpr(Op::Le, Sort::boolean(),
                           {ts.ref(idV), mkReal(std::to_string(4 + i) + ".0")}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_fail_" + std::to_string(i),
            .cond = mkExpr(Op::Lt, Sort::boolean(),
                           {ts.ref(idCnt), mkBV(static_cast<uint64_t>(2 + i), 4)}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Cover,
            .name = "c_hit_" + std::to_string(i),
            .cond = mkExpr(Op::Eq, Sort::boolean(),
                           {ts.ref(idCnt), mkBV(static_cast<uint64_t>(1 + i), 4)}),
            .enable = mkTrue(),
        });
    }
    for (int i = 0; i < 2; ++i) {
        ts.properties.push_back({
            .kind = Property::Kind::Cover,
            .name = "c_unreach_" + std::to_string(i),
            .cond = mkExpr(Op::Gt, Sort::boolean(),
                           {ts.ref(idV), mkReal(std::to_string(5 + i) + ".0")}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_vacuous_" + std::to_string(i),
            .cond = mkTrue(),
            .enable = mkTrue(),
            .antecedent = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("-1.0")}),
        });
    }

    auto baseline = check(ts, {.depth = 6, .engine = Engine::KInduction, .enableCoi = true, .jobs = 1});
    REQUIRE(baseline.results.size() == 16);

    for (int iter = 0; iter < 5; ++iter) {
        auto par =
            check(ts, {.depth = 6, .engine = Engine::KInduction, .enableCoi = true, .jobs = 8});
        REQUIRE(par.results.size() == baseline.results.size());
        CHECK(par.warnings == baseline.warnings);
        for (size_t i = 0; i < baseline.results.size(); ++i) {
            CHECK(par.results[i].name == baseline.results[i].name);
            CHECK(par.results[i].status == baseline.results[i].status);
            CHECK(par.results[i].vacuous == baseline.results[i].vacuous);
            CHECK(par.results[i].inductionK == baseline.results[i].inductionK);
            if (baseline.results[i].cex) {
                REQUIRE(par.results[i].cex.has_value());
                CHECK(par.results[i].cex->failCycle == baseline.results[i].cex->failCycle);
            }
        }
    }
}
