// SPDX-License-Identifier: MIT
// Comprehensive unit tests for the unbounded k-Induction model checking engine.

#include "bmc.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

const PropertyResult* findResult(const BmcReport& report, const std::string& name) {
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

    auto report = proveKInduction(ts, {.depth = 8});
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].status == CheckStatus::Pass);
    CHECK_FALSE(report.results[0].inductionK.has_value());
    CHECK_FALSE(report.results[0].cex.has_value());
    CHECK(report.allPassed());
    CHECK_FALSE(report.allProven());

    auto formatted = formatReport(ts, report);
    CHECK(formatted.find("[PASS] p_never_3") != std::string::npos);
    CHECK(formatted.find("k-induction inconclusive up to k=7") != std::string::npos);
}
