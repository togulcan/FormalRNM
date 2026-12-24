// SPDX-License-Identifier: MIT
// Unit tests for the BMC engine: unrolling, properties, and limits.

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"
#include "prover_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;
using namespace formalrnm::test;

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
