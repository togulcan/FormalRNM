// SPDX-License-Identifier: MIT
// Unit tests for Cone-of-Influence (COI) pruning and counterexample lifting.

#include "bmc.hpp"
#include "cex_extractor.hpp"
#include "coi.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace formalrnm;
using namespace formalrnm::ir;

TEST_CASE("COI prunes unrelated inputs, wires, and state machines", "[coi]") {
    TransitionSystem ts;
    ts.top = "multi_channel";

    // Channel 0 (in COI of p_ch0)
    auto idV0 = ts.addSignal({.name = "v0", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idW0 = ts.addSignal({.name = "w0", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idS0 = ts.addSignal({.name = "s0", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[idW0].def = mkExpr(Op::Add, Sort::real(), {ts.ref(idV0), mkReal("1.0")});
    ts.signals[idS0].init = mkBV(0, 4);
    ts.signals[idS0].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(idS0), mkBV(1, 4)});

    // Channel 1 (completely unrelated to p_ch0)
    auto idV1 = ts.addSignal({.name = "v1", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idW1 = ts.addSignal({.name = "w1", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idS1 = ts.addSignal({.name = "s1", .sort = Sort::bv(8), .kind = SignalKind::State});
    ts.signals[idW1].def = mkExpr(Op::Mul, Sort::real(), {ts.ref(idV1), mkReal("2.0")});
    ts.signals[idS1].init = mkBV(0, 8);
    ts.signals[idS1].next = mkExpr(Op::Add, Sort::bv(8), {ts.ref(idS1), mkBV(1, 8)});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_ch0",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idS0), mkBV(3, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_ch1",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idW1), mkReal("0.0")}),
        .enable = mkTrue(),
    });

    auto coi = pruneConeOfInfluence(ts, {"p_ch0"});
    CHECK(coi.originalSignalCount == 6);
    // Only s0 is needed for p_ch0! v0, w0, v1, w1, s1 are all pruned.
    CHECK(coi.prunedSignalCount == 1);
    CHECK(coi.removedSignalCount() == 5);
    CHECK(coi.pruned.find("s0").has_value());
    CHECK_FALSE(coi.pruned.find("s1").has_value());
    CHECK_FALSE(coi.pruned.find("v1").has_value());

    // Counterexample lifted back from COI-pruned BMC must have full original width.
    auto report = check(ts, {.depth = 5, .property = "p_ch0", .enableCoi = true});
    REQUIRE(report.results.size() == 1);
    CHECK(report.results[0].status == CheckStatus::Fail);
    REQUIRE(report.results[0].cex.has_value());
    CHECK(report.results[0].cex->failCycle == 3);
    REQUIRE(report.results[0].cex->cycles[3].values.size() == ts.signals.size());
    CHECK(report.results[0].cex->cycles[3].values[idS0].asUint64() == 3);
}

TEST_CASE("COI retains transitive wire, init, and property enable dependencies", "[coi]") {
    TransitionSystem ts;
    ts.top = "transitive_coi";

    auto idIn = ts.addSignal({.name = "in_r", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idInitIn = ts.addSignal({.name = "init_r", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idEn = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idW1 = ts.addSignal({.name = "w1", .sort = Sort::real(), .kind = SignalKind::Wire});
    auto idSt = ts.addSignal({.name = "st", .sort = Sort::real(), .kind = SignalKind::State});
    auto idW2 = ts.addSignal({.name = "w2", .sort = Sort::real(), .kind = SignalKind::Wire});
    ts.addSignal({.name = "dead_wire", .sort = Sort::bv(8), .kind = SignalKind::Wire, .def = mkBV(5, 8)});

    ts.signals[idW1].def = mkExpr(Op::Add, Sort::real(), {ts.ref(idIn), mkReal("1.0")});
    ts.signals[idSt].init = ts.ref(idInitIn);
    ts.signals[idSt].next = ts.ref(idW1);
    ts.signals[idW2].def = mkExpr(Op::Mul, Sort::real(), {ts.ref(idSt), mkReal("2.0")});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_trans",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idW2), mkReal("0.0")}),
        .enable = ts.ref(idEn),
    });

    auto coi = pruneConeOfInfluence(ts, {"p_trans"});
    CHECK(coi.pruned.find("en").has_value());
    CHECK(coi.pruned.find("w2").has_value());
    CHECK(coi.pruned.find("st").has_value());
    CHECK(coi.pruned.find("init_r").has_value());
    CHECK(coi.pruned.find("w1").has_value());
    CHECK(coi.pruned.find("in_r").has_value());
    CHECK_FALSE(coi.pruned.find("dead_wire").has_value());
    CHECK(coi.removedSignalCount() == 1);
}

TEST_CASE("COI counterexample lifting reconstructs pruned alias wires faithfully", "[coi]") {
    TransitionSystem ts;
    ts.top = "alias_lift";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::Input});
    // `alias_y = x + 1.0` is NOT referenced by `p_x_lt_5`, so COI prunes it during solving.
    auto idY = ts.addSignal({.name = "alias_y", .sort = Sort::real(), .kind = SignalKind::Wire});
    ts.signals[idY].def = mkExpr(Op::Add, Sort::real(), {ts.ref(idX), mkReal("1.0")});

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_x_lt_5",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idX), mkReal("5.0")}),
        .enable = mkTrue(),
    });

    auto coi = pruneConeOfInfluence(ts, {"p_x_lt_5"});
    CHECK_FALSE(coi.pruned.find("alias_y").has_value());

    auto report = check(ts, {.depth = 1, .property = "p_x_lt_5", .enableCoi = true});
    REQUIRE(report.results.size() == 1);
    REQUIRE(report.results[0].status == CheckStatus::Fail);
    REQUIRE(report.results[0].cex.has_value());

    double xVal = report.results[0].cex->cycles[0].values[idX].approx;
    double yVal = report.results[0].cex->cycles[0].values[idY].approx;
    CHECK(xVal >= 5.0);
    // Reconstructed alias_y MUST satisfy alias_y == x + 1.0 (not zero-filled 0.0)!
    CHECK(std::abs(yVal - (xVal + 1.0)) < 1e-9);
}

TEST_CASE("COI preserves contradictory assumes for vacuity soundness", "[coi]") {
    TransitionSystem ts;
    ts.top = "coi_vacuous";
    auto idV = ts.addSignal({.name = "v", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.addSignal({.name = "unused", .sort = Sort::bv(8), .kind = SignalKind::Input});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_contra",
        .cond = mkAnd(mkExpr(Op::Gt, Sort::boolean(), {ts.ref(idV), mkReal("5.0")}),
                      mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idV), mkReal("1.0")})),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_false",
        .cond = mkFalse(),
        .enable = mkTrue(),
    });

    auto coi = pruneConeOfInfluence(ts, {"p_false"});
    CHECK(coi.pruned.find("v").has_value());
    CHECK_FALSE(coi.pruned.find("unused").has_value());

    // Direct CoiPruner usage matches free-function wrapper.
    auto coiDirect = CoiPruner(ts).prune({"p_false"});
    CHECK(coiDirect.prunedSignalCount == coi.prunedSignalCount);
    CHECK(coiDirect.removedSignalCount() == coi.removedSignalCount());

    auto reportOn = check(ts, {.depth = 2, .enableCoi = true});
    auto reportOff = check(ts, {.depth = 2, .enableCoi = false});
    CHECK(reportOn.allPassed());
    CHECK(reportOff.allPassed());
}

TEST_CASE("CoiPruner::pruneForAssumes keeps only assume cone and prune keeps antecedents", "[coi]") {
    TransitionSystem ts;
    ts.top = "coi_assume_ant";

    auto idAssume = ts.addSignal({.name = "a_sig", .sort = Sort::real(), .kind = SignalKind::Input});
    auto idAnt = ts.addSignal({.name = "ant_sig", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto idAssert = ts.addSignal({.name = "p_sig", .sort = Sort::bv(4), .kind = SignalKind::Input});
    auto idCover = ts.addSignal({.name = "c_sig", .sort = Sort::bv(4), .kind = SignalKind::Input});

    ts.properties.push_back({
        .kind = Property::Kind::Assume,
        .name = "a_bound",
        .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(idAssume), mkReal("0.0")}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_only",
        .cond = mkExpr(Op::Lt, Sort::boolean(), {ts.ref(idAssert), mkBV(8, 4)}),
        .enable = mkTrue(),
    });
    ts.properties.push_back({
        .kind = Property::Kind::Cover,
        .name = "c_ant",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idCover), mkBV(1, 4)}),
        .enable = mkTrue(),
        .antecedent = ts.ref(idAnt),
    });

    auto aCoi = CoiPruner(ts).pruneForAssumes();
    CHECK(aCoi.pruned.find("a_sig").has_value());
    CHECK_FALSE(aCoi.pruned.find("ant_sig").has_value());
    CHECK_FALSE(aCoi.pruned.find("p_sig").has_value());
    CHECK_FALSE(aCoi.pruned.find("c_sig").has_value());
    CHECK(aCoi.pruned.properties.size() == 1);

    auto cCoi = CoiPruner(ts).prune({"c_ant"});
    CHECK(cCoi.pruned.find("a_sig").has_value());
    CHECK(cCoi.pruned.find("ant_sig").has_value());
    CHECK(cCoi.pruned.find("c_sig").has_value());
    CHECK_FALSE(cCoi.pruned.find("p_sig").has_value());
    REQUIRE(cCoi.pruned.covers().size() == 1);
    REQUIRE(cCoi.pruned.covers()[0]->antecedent != nullptr);
}

TEST_CASE("COI counterexample lifting marks pruned signals unknown and warns when reconstruction fails",
          "[coi][cex]") {
    // Construct a synthetic IR where an unrelated pruned wire has an unsatisfiable self-contradiction
    // (w == !w) so COI witness reconstruction cannot find a valid assignment for the pruned cone.
    TransitionSystem ts;
    ts.top = "lift_fallback";

    auto idX = ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
    auto idBad = ts.addSignal({.name = "bad_wire", .sort = Sort::boolean(), .kind = SignalKind::Wire});
    auto idBadReal =
        ts.addSignal({.name = "bad_real", .sort = Sort::real(), .kind = SignalKind::Input});
    ts.signals[idBad].def = mkNot(ts.ref(idBad)); // unsatisfiable pruned cone!

    ts.properties.push_back({
        .kind = Property::Kind::Assert,
        .name = "p_x_zero",
        .cond = mkExpr(Op::Eq, Sort::boolean(), {ts.ref(idX), mkBV(0, 4)}),
        .enable = mkTrue(),
    });

    auto coi = CoiPruner(ts).prune({"p_x_zero"});
    REQUIRE(coi.removedSignalCount() == 2);

    Counterexample prunedCex;
    prunedCex.failCycle = 0;
    prunedCex.cycles = {{.cycle = 0, .values = {TraceValue::bv("0101")}}};

    std::vector<std::string> warnings;
    auto cex = prover::CounterexampleExtractor::lift(prunedCex, ts, coi, &warnings);
    CHECK(cex.hasUnknownSignals);
    CHECK_FALSE(cex.warning.empty());
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0] == cex.warning);

    REQUIRE(cex.cycles.size() == 1);
    REQUIRE(cex.cycles[0].values.size() == 3);
    // Active COI signal `x` keeps its concrete failing value; pruned signals are marked '?' (NOT 0!).
    CHECK_FALSE(cex.cycles[0].values[idX].isUnknown());
    CHECK(cex.cycles[0].values[idX].asUint64() == 5);
    CHECK(cex.cycles[0].values[idBad].isUnknown());
    CHECK(cex.cycles[0].values[idBad].str() == "?");
    CHECK(cex.cycles[0].values[idBadReal].isUnknown());
    CHECK(cex.cycles[0].values[idBadReal].str() == "?");

    auto table = formatTrace(ts, cex);
    CHECK(table.find('?') != std::string::npos);
}
