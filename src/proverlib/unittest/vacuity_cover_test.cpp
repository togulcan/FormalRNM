// SPDX-License-Identifier: MIT
// Unit tests for SVA `cover property` witnesses and vacuity / assumption sanity checks.

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"
#include "vcd.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>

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

TEST_CASE("cover finds shortest reachable witness trace with COI lifting and VCD", "[cover]") {
    TransitionSystem ts;
    ts.top = "cover_cnt";

    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    auto idAlias = ts.addSignal({.name = "cnt_plus1", .sort = Sort::bv(4), .kind = SignalKind::Wire});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});
    ts.signals[idAlias].def = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_hits_zero",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(0, 4)}),
        .enable = mkTrue(),
        .location = "cnt.sv:10",
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_hits_three",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
        .enable = mkTrue(),
        .location = "cnt.sv:11",
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_never_ten_in_depth5",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(10, 4)}),
        .enable = mkTrue(),
        .location = "cnt.sv:12",
    });

    for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
        DYNAMIC_SECTION("engine=" << toString(eng)) {
            auto report = check(ts, {.depth = 5, .engine = eng, .enableCoi = true});
            CHECK_FALSE(report.allPassed()); // c_never_ten_in_depth5 is Unreachable

            auto* r0 = findResult(report, "c_hits_zero");
            auto* r3 = findResult(report, "c_hits_three");
            auto* r10 = findResult(report, "c_never_ten_in_depth5");
            REQUIRE(r0 != nullptr);
            REQUIRE(r3 != nullptr);
            REQUIRE(r10 != nullptr);

            CHECK(r0->isCover());
            CHECK(r0->status == CheckStatus::Covered);
            REQUIRE(r0->cex.has_value());
            CHECK(r0->cex->failCycle == 0);
            // Pruned wire `cnt_plus1` must be faithfully lifted (0 + 1 == 1).
            CHECK(r0->cex->cycles[0].values[idAlias].asUint64() == 1);

            CHECK(r3->status == CheckStatus::Covered);
            REQUIRE(r3->cex.has_value());
            CHECK(r3->cex->failCycle == 3);
            CHECK(r3->cex->cycles[3].values[idCnt].asUint64() == 3);
            CHECK(r3->cex->cycles[3].values[idAlias].asUint64() == 4);

            std::ostringstream vcd;
            writeVcd(vcd, ts, *r3->cex);
            CHECK(vcd.str().find("#3") != std::string::npos);

            CHECK(r10->status == CheckStatus::Unreachable);
            CHECK_FALSE(r10->cex.has_value());

            auto formatted = formatReport(ts, report);
            CHECK(formatted.find("[COVERED] c_hits_three (cnt.sv:11) at cycle 3") !=
                  std::string::npos);
            CHECK(formatted.find("[UNREACHABLE] c_never_ten_in_depth5") != std::string::npos);
        }
    }
}

TEST_CASE("cover of implication requires antecedent to hold (non-vacuous hit)", "[cover]") {
    TransitionSystem ts;
    ts.top = "cover_imp";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_x_range",
        .cond = mkAnd(mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idX), mkReal("0.0")}),
                      mkExpr(Op::Le, Sort::boolean(), {ts.ref(idX), mkReal("1.0")})),
        .enable = mkTrue(),
    });

    // Antecedent (x > 2.0) is impossible; a vacuous cover would wrongly succeed!
    auto antImpossible = mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idX), mkReal("2.0")});
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_vacuous_imp",
        .cond = mkImplies(antImpossible, mkTrue()),
        .enable = mkTrue(),
        .antecedent = antImpossible,
    });

    // Antecedent (x >= 0.8) && consequent (x <= 0.9) is satisfiable!
    auto antValid = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idX), mkReal("0.8")});
    auto consValid = mkExpr(Op::Le, Sort::boolean(), {ts.ref(idX), mkReal("0.9")});
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_valid_imp",
        .cond = mkImplies(antValid, consValid),
        .enable = mkTrue(),
        .antecedent = antValid,
    });

    auto report = check(ts, {.depth = 3});
    auto* rVac = findResult(report, "c_vacuous_imp");
    auto* rVal = findResult(report, "c_valid_imp");
    REQUIRE(rVac != nullptr);
    REQUIRE(rVal != nullptr);

    CHECK(rVac->status == CheckStatus::Unreachable);
    CHECK(rVal->status == CheckStatus::Covered);
    REQUIRE(rVal->cex.has_value());
    double xVal = rVal->cex->cycles[0].values[idX].approx;
    CHECK(xVal >= 0.8 - 1e-9);
    CHECK(xVal <= 0.9 + 1e-9);
}

TEST_CASE("VacuityChecker detects immediate and delayed contradictory assumptions", "[vacuity]") {
    SECTION("conflict at cycle 0") {
        TransitionSystem ts;
        ts.top = "bad_assumes_0";
        auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_contra",
            .cond = mkAnd(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idV), mkReal("5.0")}),
                          mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.0")})),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_never",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });

        CHECK(ConsistencyChecker(ts).checkAssumptions({.depth = 5}).conflictCycle == 0);
        auto vacRep = VacuityChecker(ts).check({.depth = 5});
        CHECK_FALSE(vacRep.assumptionsConsistent);
        CHECK(vacRep.assumeConflictCycle == 0);
        CHECK(vacRep.hasVacuousProperties());
        CHECK_FALSE(vacRep.ok());

        for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
            auto rep = check(ts, {.depth = 5, .engine = eng, .strictVacuity = false});
            CHECK_FALSE(rep.assumptionsConsistent);
            CHECK(rep.assumeConflictCycle == 0);
            CHECK(rep.hasVacuousProperties());
            CHECK(rep.allPassed()); // non-strict preserves warning-only behavior

            auto strictRep = check(ts, {.depth = 5, .engine = eng, .strictVacuity = true});
            CHECK_FALSE(strictRep.allPassed());
            CHECK_FALSE(strictRep.allProven());
        }
    }

    SECTION("delayed conflict at cycle 3") {
        TransitionSystem ts;
        ts.top = "bad_assumes_3";
        auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
        ts.signals[idCnt].init = mkBV(0, 4);
        ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});

        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_lt_3",
            .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_ok",
            .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(10, 4)}),
            .enable = mkTrue(),
        });

        CHECK_FALSE(ConsistencyChecker(ts).checkAssumptions({.depth = 3}).conflictCycle.has_value());
        CHECK(ConsistencyChecker(ts).checkAssumptions({.depth = 6}).conflictCycle == 3);

        auto rep = check(ts, {.depth = 6, .strictVacuity = true});
        CHECK_FALSE(rep.assumptionsConsistent);
        CHECK(rep.assumeConflictCycle == 3);
        CHECK_FALSE(rep.allPassed());

        auto formatted = formatReport(ts, rep);
        CHECK(formatted.find("[WARN] assumptions become unsatisfiable at cycle 3") !=
              std::string::npos);
    }
}

TEST_CASE("VacuityChecker flags dead antecedent and handles delayed trigger under k-Induction",
          "[vacuity]") {
    TransitionSystem ts;
    ts.top = "vacuity_triggers";

    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkIte(mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idCnt), mkBV(5, 4)}),
                                   mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)}),
                                   mkBV(5, 4));

    // Dead antecedent: cnt never reaches 9.
    auto deadAnt = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(9, 4)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_dead",
        .cond = mkImplies(deadAnt, mkFalse()),
        .enable = mkTrue(),
        .antecedent = deadAnt,
        .location = "v.sv:10",
    });

    // Delayed trigger: cnt == 3 holds at cycle 3, yet p_delayed is 1-inductive (proven at k=1)!
    auto delayedAnt = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_delayed",
        .cond = mkImplies(delayedAnt, mkExpr(Op::Le, Sort::boolean(), {ts.ref(idCnt), mkBV(5, 4)})),
        .enable = mkTrue(),
        .antecedent = delayedAnt,
        .location = "v.sv:11",
    });

    auto vacRep = VacuityChecker(ts).check({.depth = 6});
    CHECK(vacRep.assumptionsConsistent);
    CHECK(vacRep.hasVacuousProperties());
    REQUIRE(vacRep.properties.size() == 2);
    CHECK_FALSE(vacRep.properties[0].triggered);
    CHECK(vacRep.properties[1].triggered);
    CHECK(vacRep.properties[1].firstTriggerCycle == 3);
    REQUIRE(vacRep.properties[1].witness.has_value());

    auto vacTxt = formatVacuityReport(ts, vacRep);
    CHECK(vacTxt.find("[VACUOUS] p_dead") != std::string::npos);
    CHECK(vacTxt.find("[NON-VACUOUS] p_delayed") != std::string::npos);

    for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
        DYNAMIC_SECTION("engine=" << toString(eng)) {
            auto rep = check(ts, {.depth = 6, .engine = eng, .strictVacuity = true});
            auto* rDead = findResult(rep, "p_dead");
            auto* rDel = findResult(rep, "p_delayed");
            REQUIRE(rDead != nullptr);
            REQUIRE(rDel != nullptr);

            CHECK(rDead->vacuous);
            CHECK_FALSE(rDel->vacuous); // k-Induction MUST scan past k=1 to find t=3!
            CHECK_FALSE(rep.allPassed());

            auto txt = formatReport(ts, rep);
            CHECK(txt.find("[VACUOUS]") != std::string::npos);
        }
    }
}

TEST_CASE("Mixed Assert + Cover report semantics and property filtering", "[cover]") {
    TransitionSystem ts;
    ts.top = "mixed_assert_cover";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_reflexive",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), ts.ref(idX)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_reachable",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), mkBV(7, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_unreachable",
        .cond = mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idX), mkBV(15, 4)}),
        .enable = mkTrue(),
    });

    SECTION("all asserts proven + one cover unreachable => !allPassed && !allProven") {
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction});
        CHECK_FALSE(rep.allPassed());
        CHECK_FALSE(rep.allProven());
        CHECK(findResult(rep, "p_reflexive")->status == CheckStatus::Proven);
        CHECK(findResult(rep, "c_reachable")->status == CheckStatus::Covered);
        CHECK(findResult(rep, "c_unreachable")->status == CheckStatus::Unreachable);
    }

    SECTION("cover-only report: allPassed == true, allProven == false") {
        auto rep = check(ts, {.depth = 2, .property = "c_reachable", .engine = Engine::KInduction});
        REQUIRE(rep.results.size() == 1);
        CHECK(rep.results[0].status == CheckStatus::Covered);
        CHECK(rep.allPassed());
        CHECK_FALSE(rep.allProven());
    }

    SECTION("unknown property filter throws") {
        CHECK_THROWS_AS(check(ts, {.depth = 2, .property = "does_not_exist"}), std::runtime_error);
        CHECK_THROWS_AS(check(ts, {.depth = 2, .property = "does_not_exist",
                                   .engine = Engine::KInduction}),
                        std::runtime_error);
        CHECK_THROWS_AS(VacuityChecker(ts).check({.depth = 2, .property = "does_not_exist"}),
                        std::runtime_error);
    }

    SECTION("mixed Proven assert + Covered cover => allPassed && allProven") {
        ts.properties.pop_back(); // drop c_unreachable
        auto rep = check(ts, {.depth = 2, .engine = Engine::KInduction});
        CHECK(rep.allPassed());
        CHECK(rep.allProven());
    }
}

TEST_CASE("Empty target, depth=0, and checkVacuity=false boundary behavior", "[cover][vacuity]") {
    SECTION("assumes-only design still detects contradictory assumptions") {
        TransitionSystem ts;
        ts.top = "assumes_only";
        auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_bad",
            .cond = mkAnd(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idV), mkReal("3.0")}),
                          mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.0")})),
            .enable = mkTrue(),
        });

        for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
            auto rep = check(ts, {.depth = 3, .engine = eng, .checkVacuity = true});
            CHECK_FALSE(rep.assumptionsConsistent);
            CHECK(rep.assumeConflictCycle == 0);
            CHECK_FALSE(rep.warnings.empty());
        }
        CHECK(ConsistencyChecker(ts).checkAssumptions({.depth = 3}).conflictCycle == 0);
    }

    SECTION("depth=0 handles Assert, Cover, and contradictory Assume cleanly") {
        TransitionSystem ts;
        ts.top = "depth_zero";
        auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_bad",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_a",
            .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idV), ts.ref(idV)}),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Cover,
            .name = "c_a",
            .cond = mkTrue(),
            .enable = mkTrue(),
        });

        auto bmcRep = check(ts, {.depth = 0, .engine = Engine::Bmc});
        CHECK(bmcRep.results.size() == 2);
        auto vacRep = VacuityChecker(ts).check({.depth = 0});
        CHECK(vacRep.assumptionsConsistent);
        CHECK(vacRep.properties.size() == 1);
        CHECK_FALSE(ConsistencyChecker(ts).checkAssumptions({.depth = 0}).conflictCycle.has_value());
    }

    SECTION("checkVacuity=false suppresses warnings and vacuous flags") {
        TransitionSystem ts;
        ts.top = "suppress_vacuity";
        ts.properties.push_back({
            .kind = Property::Kind::Assume,
            .name = "a_bad",
            .cond = mkFalse(),
            .enable = mkTrue(),
        });
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_dead",
            .cond = mkTrue(),
            .enable = mkFalse(),
        });

        for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
            auto rep = check(ts, {.depth = 4, .engine = eng, .checkVacuity = false,
                                  .strictVacuity = true});
            CHECK(rep.assumptionsConsistent);
            CHECK(rep.warnings.empty());
            CHECK_FALSE(rep.results[0].vacuous);
            CHECK(rep.allPassed());
        }
    }
}

TEST_CASE("Delayed enable monitor (|=> pattern) cover hit, vacuity, and COI parity",
          "[cover][vacuity]") {
    TransitionSystem ts;
    ts.top = "delayed_enable";

    auto idCnt = ts.addSignal({.name = "cnt", .sort = Sort::bv(4), .kind = SignalKind::State});
    auto idUnused = ts.addSignal({.name = "unused", .sort = Sort::bv(8), .kind = SignalKind::Input});
    (void)idUnused;
    auto idMon = ts.addSignal({.name = "__mon_imp_0",
                               .sort = Sort::boolean(),
                               .kind = SignalKind::State,
                               .isMonitor = true});
    ts.signals[idCnt].init = mkBV(0, 4);
    ts.signals[idCnt].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idCnt), mkBV(1, 4)});
    // Fires 1 cycle after cnt == 2, i.e., at cycle 3!
    ts.signals[idMon].init = mkFalse();
    ts.signals[idMon].next = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(2, 4)});

    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_after_cnt2",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
        .enable = ts.ref(idMon),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_after_cnt2",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idCnt), mkBV(3, 4)}),
        .enable = ts.ref(idMon),
    });

    // At depth=3 (cycles 0..2), enable never fires -> unreachable + vacuous!
    auto vac3 = VacuityChecker(ts).check({.depth = 3, .property = "p_after_cnt2"});
    CHECK_FALSE(vac3.properties[0].triggered);
    auto cov3 = check(ts, {.depth = 3, .property = "c_after_cnt2"});
    CHECK(cov3.results[0].status == CheckStatus::Unreachable);

    // At depth=5 (cycles 0..4), COI ON and OFF must agree on exact cycle 3!
    for (bool coi : {true, false}) {
        DYNAMIC_SECTION("enableCoi=" << coi) {
            auto vac5 = VacuityChecker(ts).check(
                {.depth = 5, .property = "p_after_cnt2", .enableCoi = coi});
            CHECK(vac5.assumptionsConsistent);
            REQUIRE(vac5.properties.size() == 1);
            CHECK(vac5.properties[0].triggered);
            CHECK(vac5.properties[0].firstTriggerCycle == 3);

            auto cov5 = check(ts, {.depth = 5, .property = "c_after_cnt2", .enableCoi = coi});
            CHECK(cov5.results[0].status == CheckStatus::Covered);
            REQUIRE(cov5.results[0].cex.has_value());
            CHECK(cov5.results[0].cex->failCycle == 3);

            auto ind5 = check(ts, {.depth = 5, .property = "p_after_cnt2",
                                   .engine = Engine::KInduction, .enableCoi = coi});
            CHECK_FALSE(ind5.results[0].vacuous);
        }
    }
}

TEST_CASE("A wire that reads other bits of itself is not a combinational cycle", "[vacuity]") {
    TransitionSystem ts;
    ts.top = "chain";
    const auto x = ts.addSignal({.name = "x", .sort = Sort::bv(2), .kind = SignalKind::Input});
    const auto y = ts.addSignal({.name = "y", .sort = Sort::bv(2), .kind = SignalKind::Wire});
    // y[0] = x, y[1] = y[0]
    ts.signals[y].def =
        mkExpr(Op::Concat, Sort::bv(2), {mkExtract(ts.ref(y), 0, 0), mkExtract(ts.ref(x), 0, 0)});
    CHECK_FALSE(ConsistencyChecker::hasCombinationalOrInitCycle(ts));
    // y[0] = y[1], y[1] = y[0]
    ts.signals[y].def =
        mkExpr(Op::Concat, Sort::bv(2), {mkExtract(ts.ref(y), 0, 0), mkExtract(ts.ref(y), 1, 1)});
    CHECK(ConsistencyChecker::hasCombinationalOrInitCycle(ts));
}

TEST_CASE("VacuityChecker reports UNSAT transition relation, unknown vacuity, and TS warnings",
          "[vacuity]") {
    SECTION("unsatisfiable transition relation in VacuityChecker") {
        TransitionSystem ts;
        ts.top = "unsat_tr_vac";
        auto idOsc = ts.addSignal({.name = "osc", .sort = Sort::boolean(), .kind = SignalKind::Wire});
        ts.signals[idOsc].def = mkNot(ts.ref(idOsc));
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_any",
            .cond = mkTrue(),
            .enable = mkTrue(),
        });

        CHECK(ConsistencyChecker::hasCombinationalOrInitCycle(ts));
        CHECK(ConsistencyChecker(ts).checkTransitionRelation({.depth = 4}).conflictCycle == 0);
        auto vrep = VacuityChecker(ts).check({.depth = 4});
        CHECK_FALSE(vrep.transitionRelationConsistent);
        CHECK(vrep.trConflictCycle == 0);
        CHECK_FALSE(vrep.ok());
        auto formatted = formatVacuityReport(ts, vrep);
        CHECK(formatted.find("[ERROR] Transition relation unsatisfiable at cycle 0") !=
              std::string::npos);
    }

    SECTION("TransitionSystem warnings propagate into BmcReport and formatReport") {
        TransitionSystem ts;
        ts.top = "warn_prop";
        ts.warnings.push_back("delay on continuous assignment at dut.sv:4 is ignored");
        auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
        ts.properties.push_back({
            .kind = Property::Kind::Assert,
            .name = "p_id",
            .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), ts.ref(idX)}),
            .enable = mkTrue(),
        });

        for (Engine eng : {Engine::Bmc, Engine::KInduction}) {
            auto rep = check(ts, {.depth = 2, .engine = eng});
            REQUIRE(rep.warnings.size() == 1);
            CHECK(rep.warnings[0].find("delay on continuous assignment") != std::string::npos);
            auto formatted = formatReport(ts, rep);
            CHECK(formatted.find("[WARN] delay on continuous assignment") != std::string::npos);
        }
    }

    SECTION("VacuityReport distinguishes unknown trigger from vacuous trigger") {
        TransitionSystem ts;
        ts.top = "unk_vac_fmt";
        VacuityReport vrep;
        vrep.depth = 5;
        vrep.properties.push_back({
            .name = "p_unk",
            .location = "nl.sv:10",
            .triggered = false,
            .triggerUnknown = true,
            .detail = "incomplete",
        });
        CHECK_FALSE(vrep.hasVacuousProperties());
        CHECK(vrep.hasUnknownVacuity());
        CHECK_FALSE(vrep.ok());
        auto txt = formatVacuityReport(ts, vrep);
        CHECK(txt.find("[UNKNOWN] p_unk (nl.sv:10)") != std::string::npos);
        CHECK(txt.find("[VACUOUS]") == std::string::npos);
    }
}

TEST_CASE("a solver that gives up on the assumptions leaves a warning", "[vacuity][limits]") {
    TransitionSystem ts;
    ts.top = "unconfirmed_assumptions";
    const auto a =
        ts.ref(ts.addSignal({.name = "a", .sort = Sort::bv(32), .kind = SignalKind::Input}));
    const auto b =
        ts.ref(ts.addSignal({.name = "b", .sort = Sort::bv(32), .kind = SignalKind::Input}));
    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_heavy",
        .cond = mkExpr(Op::Eq, Sort::boolean(),
                       {mkExpr(Op::Mul, Sort::bv(32), {a, b}), mkBV(0x1234567u, 32)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_a",
        .cond = mkExpr(Op::Ne, Sort::boolean(), {a, mkBV(0, 32)}),
        .enable = mkTrue(),
    });

    const auto warned = [&](uint64_t rlimit) {
        const auto report = check(ts, {.depth = 1, .rlimit = rlimit});
        CHECK(report.assumptionsConsistent);
        return std::ranges::any_of(report.warnings, [](const std::string& warning) {
            return warning.find("could not confirm that the assumptions are satisfiable") !=
                   std::string::npos;
        });
    };
    CHECK(warned(1));
    CHECK_FALSE(warned(0));
}
