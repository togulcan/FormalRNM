// SPDX-License-Identifier: MIT
// Unit tests for the Spacer engine and for idle-cycle skipping in event-driven systems.

#include "bmc.hpp"
#include "ir.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

ExprPtr eq(const ExprPtr& a, const ExprPtr& b) { return mkExpr(Op::Eq, Sort::boolean(), {a, b}); }

/// Two reals that move in opposite directions by an arbitrary input; `a + b == 0` is inductive,
/// but `en -> a + b == 0` is not k-inductive for any k.
TransitionSystem differentialPair(const char* aName = "a") {
    TransitionSystem ts;
    ts.top = "pair";
    auto step = ts.addSignal({.name = "step", .sort = Sort::real(), .kind = SignalKind::Input});
    auto en = ts.addSignal({.name = "en", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto a = ts.addSignal({.name = aName, .sort = Sort::real(), .kind = SignalKind::State});
    auto b = ts.addSignal({.name = "b", .sort = Sort::real(), .kind = SignalKind::State});
    ts.signals[a].init = mkReal("0");
    ts.signals[b].init = mkReal("0");
    ts.signals[a].next = mkExpr(Op::Add, Sort::real(), {ts.ref(a), ts.ref(step)});
    ts.signals[b].next = mkExpr(Op::Sub, Sort::real(), {ts.ref(b), ts.ref(step)});
    auto sum = mkExpr(Op::Add, Sort::real(), {ts.ref(a), ts.ref(b)});
    ts.properties.push_back({.kind = Property::Kind::Assert,
                             .name = "p_sum",
                             .cond = eq(sum, mkReal("0")),
                             .enable = ts.ref(en)});
    ts.properties.push_back({.kind = Property::Kind::Cover,
                             .name = "c_sum_off",
                             .cond = mkNot(eq(sum, mkReal("0"))),
                             .enable = mkTrue()});
    return ts;
}

/// Free-running counter with a property and a cover at `target`.
TransitionSystem counter(uint32_t width, uint64_t target) {
    TransitionSystem ts;
    ts.top = "counter";
    auto n = ts.addSignal({.name = "n", .sort = Sort::bv(width), .kind = SignalKind::State});
    ts.signals[n].init = mkBV(0, width);
    ts.signals[n].next = mkExpr(Op::Add, Sort::bv(width), {ts.ref(n), mkBV(1, width)});
    auto at = eq(ts.ref(n), mkBV(target, width));
    ts.properties.push_back({.kind = Property::Kind::Assert,
                             .name = "p_not_at",
                             .cond = mkNot(at),
                             .enable = mkTrue()});
    ts.properties.push_back(
        {.kind = Property::Kind::Cover, .name = "c_at", .cond = at, .enable = mkTrue()});
    return ts;
}

} // namespace

TEST_CASE("Spacer proves a relational invariant that k-Induction cannot", "[spacer]") {
    // The state name is a stress case for the invariant's variable mapping and symbol quoting.
    for (const char* name : {"a", "Inv", "u0.stage[1].v"}) {
        INFO("state name: " << name);
        auto ts = differentialPair(name);
        for (bool coi : {true, false}) {
            auto rep = check(ts, {.depth = 2, .engine = Engine::Spacer, .enableCoi = coi});
            CHECK(rep.engine == Engine::Spacer);
            REQUIRE(rep.results.size() == 2);
            CHECK(rep.results[0].status == CheckStatus::Proven);
            CHECK_FALSE(rep.results[0].vacuous);
            CHECK(rep.results[1].status == CheckStatus::Unreachable);
            CHECK(rep.results[1].detail.find("at any depth") != std::string::npos);
        }
    }
    auto ind = proveKInduction(differentialPair(), {.depth = 5, .property = "p_sum"});
    CHECK(ind.results[0].status == CheckStatus::Pass);
}

TEST_CASE("Spacer finds violations and covers beyond the BMC depth with exact traces", "[spacer]") {
    auto ts = counter(6, 25);
    auto rep = check(ts, {.depth = 3, .engine = Engine::Spacer, .jobs = 2});
    REQUIRE(rep.results.size() == 2);
    CHECK(rep.results[0].status == CheckStatus::Fail);
    CHECK(rep.results[1].status == CheckStatus::Covered);
    for (const auto& r : rep.results) {
        REQUIRE(r.cex.has_value());
        CHECK(r.cex->failCycle == 25);
        CHECK(r.cex->cycles.size() == 26);
        CHECK(r.cex->cycles.back().values[*ts.find("n")].asUint64() == 25);
    }
    CHECK_FALSE(rep.allPassed());
}

TEST_CASE("Spacer honours assumptions, stateless systems, depth 0 and limits", "[spacer]") {
    // Without the assumption the accumulator can go negative.
    TransitionSystem ts;
    ts.top = "acc";
    auto in = ts.addSignal({.name = "in", .sort = Sort::real(), .kind = SignalKind::Input});
    auto acc = ts.addSignal({.name = "acc", .sort = Sort::real(), .kind = SignalKind::State});
    ts.signals[acc].init = mkReal("0");
    ts.signals[acc].next = mkExpr(Op::Add, Sort::real(), {ts.ref(acc), ts.ref(in)});
    ts.properties.push_back(
        {.kind = Property::Kind::Assert,
         .name = "p_nonneg",
         .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(acc), mkReal("0")}),
         .enable = mkTrue()});
    CHECK(check(ts, {.depth = 1, .engine = Engine::Spacer}).results[0].status == CheckStatus::Fail);
    ts.properties.push_back(
        {.kind = Property::Kind::Assume,
         .name = "a_in",
         .cond = mkExpr(Op::Ge, Sort::boolean(), {ts.ref(in), mkReal("0")}),
         .enable = mkTrue()});
    CHECK(check(ts, {.depth = 1, .engine = Engine::Spacer}).results[0].status ==
          CheckStatus::Proven);
    CHECK(check(ts, {.depth = 0, .engine = Engine::Spacer}).results[0].status == CheckStatus::Pass);

    TransitionSystem comb;
    comb.top = "comb";
    auto x = comb.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input});
    comb.properties.push_back({.kind = Property::Kind::Assert,
                               .name = "p_refl",
                               .cond = eq(comb.ref(x), comb.ref(x)),
                               .enable = mkTrue()});
    CHECK(check(comb, {.depth = 3, .engine = Engine::Spacer}).results[0].status ==
          CheckStatus::Proven);

    // A tiny resource limit must never produce an unbounded verdict.
    auto limited = check(differentialPair(), {.depth = 2, .engine = Engine::Spacer, .rlimit = 1});
    for (const auto& r : limited.results) {
        CHECK(r.status != CheckStatus::Proven);
        CHECK(r.detail.find("at any depth") == std::string::npos);
    }
}

TEST_CASE("Event-driven systems skip idle cycles without changing verdicts", "[spacer][bmc]") {
    // Counts input changes, so an idle cycle leaves the state as it is.
    TransitionSystem ts;
    ts.top = "edges";
    auto in = ts.addSignal({.name = "in", .sort = Sort::boolean(), .kind = SignalKind::Input});
    auto prev = ts.addSignal({.name = "prev", .sort = Sort::boolean(), .kind = SignalKind::State});
    auto n = ts.addSignal({.name = "n", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[prev].init = ts.ref(in);
    ts.signals[prev].next = ts.ref(in);
    ts.signals[n].init = mkBV(0, 4);
    ts.signals[n].next =
        mkIte(eq(ts.ref(prev), ts.ref(in)), ts.ref(n),
              mkExpr(Op::Add, Sort::bv(4), {ts.ref(n), mkBV(1, 4)}));
    auto cycles = ts.addSignal({.name = "t", .sort = Sort::bv(4), .kind = SignalKind::State});
    ts.signals[cycles].init = mkBV(0, 4);
    ts.signals[cycles].next = mkExpr(Op::Add, Sort::bv(4), {ts.ref(cycles), mkBV(1, 4)});
    // Reachable only through an idle cycle: distinguishes the two modes of the unroller.
    ts.properties.push_back({.kind = Property::Kind::Cover,
                             .name = "c_idle",
                             .cond = mkAnd(eq(ts.ref(cycles), mkBV(2, 4)), eq(ts.ref(n), mkBV(0, 4))),
                             .enable = mkTrue()});
    ts.properties.push_back({.kind = Property::Kind::Cover,
                             .name = "c_three_edges",
                             .cond = eq(ts.ref(n), mkBV(3, 4)),
                             .enable = mkTrue()});
    for (Engine engine : {Engine::Bmc, Engine::KInduction}) {
        ts.eventDriven = false;
        auto plain = check(ts, {.depth = 5, .engine = engine});
        CHECK(plain.results[0].status == CheckStatus::Covered);
        CHECK(plain.results[1].status == CheckStatus::Covered);
        ts.eventDriven = true;
        auto skipping = check(ts, {.depth = 5, .engine = engine});
        CHECK(skipping.results[0].status == CheckStatus::Unreachable);
        CHECK(skipping.results[1].status == CheckStatus::Covered);
    }

    // Inputs pinned by an assumption are not a contradiction.
    ts.properties.push_back({.kind = Property::Kind::Assume,
                             .name = "a_frozen",
                             .cond = mkNot(ts.ref(in)),
                             .enable = mkTrue()});
    CHECK(check(ts, {.depth = 4}).assumptionsConsistent);
    CHECK(check(ts, {.depth = 4, .enableCoi = false}).assumptionsConsistent);
}
