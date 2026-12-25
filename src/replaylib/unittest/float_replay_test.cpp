// SPDX-License-Identifier: MIT
#include "float_replay.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>
#include <utility>
#include <vector>

using namespace formalrnm;
using namespace formalrnm::ir;

namespace {

ExprPtr cmp(Op op, const ExprPtr& l, const ExprPtr& r) {
    return mkExpr(op, Sort::boolean(), {l, r});
}

/// A register that starts at `x0` and grows by the input `step` in every cycle, and a wire `w`
/// with its value. The property is about `w`.
struct Integrator {
    TransitionSystem ts;
    SignalId step, x, w;

    explicit Integrator(ExprPtr init) {
        step = ts.addSignal({.name = "step", .sort = Sort::real(), .kind = SignalKind::Input});
        w = ts.addSignal({.name = "w", .sort = Sort::real(), .kind = SignalKind::Wire});
        x = ts.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::State});
        ts.signals[w].def = ts.ref(x);
        ts.signals[x].init = std::move(init);
        ts.signals[x].next = mkExpr(Op::Add, Sort::real(), {ts.ref(x), ts.ref(step)});
    }

    const Property& property(Property::Kind kind, ExprPtr cond, ExprPtr enable = nullptr) {
        ts.properties = {{.kind = kind, .name = "p", .cond = std::move(cond),
                          .enable = std::move(enable)}};
        return ts.properties[0];
    }

    /// `x` counts tenths exactly, as the solver does. The value of `w` is not used.
    Counterexample trace(uint32_t cycles) const {
        Counterexample cex;
        cex.failCycle = cycles - 1;
        for (uint32_t t = 0; t < cycles; ++t) {
            TraceCycle row{t, std::vector<TraceValue>(3, TraceValue::unknownReal())};
            row.values[step] = TraceValue::real("1/10", 0.1);
            row.values[x] = TraceValue::real(std::to_string(t) + "/10", t / 10.0);
            cex.cycles.push_back(std::move(row));
        }
        return cex;
    }

    FloatReplay replay(const Property& p, const Counterexample& cex) const {
        return FloatReplayer(ts, ts).replay(p, cex);
    }
};

} // namespace

TEST_CASE("Replay tells failures that need exact arithmetic from others", "[replay]") {
    Integrator d(mkReal("0.0"));
    const auto w = d.ts.ref(d.w);
    const auto trace = d.trace(11); // exactly 1.0 in the last cycle, 0.9999999999999999 in double
    using enum Property::Kind;

    CHECK(d.replay(d.property(Assert, cmp(Op::Lt, w, mkReal("1.0"))), trace) ==
          FloatReplay::NotReproduced);
    CHECK(d.replay(d.property(Assert, cmp(Op::Lt, w, mkReal("0.95"))), trace) ==
          FloatReplay::Reproduced);
    CHECK(d.replay(d.property(Cover, cmp(Op::Eq, w, mkReal("1.0"))), trace) ==
          FloatReplay::NotReproduced);
    CHECK(d.replay(d.property(Cover, cmp(Op::Gt, w, mkReal("0.95"))), trace) ==
          FloatReplay::Reproduced);
    // Not checked while disabled.
    CHECK(d.replay(d.property(Assert, cmp(Op::Lt, w, mkReal("0.95")), mkFalse()), trace) ==
          FloatReplay::NotReproduced);
    // 0.30000000000000004 violates this one long before the last cycle.
    CHECK(d.replay(d.property(Assert, cmp(Op::Ne, w, mkReal("0.30000000000000004"))), trace) ==
          FloatReplay::Reproduced);
}

TEST_CASE("Replay takes only initial values and inputs from the trace", "[replay]") {
    Integrator d(nullptr); // the initial value is arbitrary
    auto trace = d.trace(2);
    trace.cycles[0].values[d.x] = TraceValue::real("5", 5.0);
    trace.cycles[1].values[d.x] = TraceValue::real("7", 7.0); // wrong on purpose
    const auto isFivePointOne = cmp(Op::Eq, d.ts.ref(d.w), mkReal("5.1"));
    CHECK(d.replay(d.property(Property::Kind::Cover, isFivePointOne), trace) ==
          FloatReplay::Reproduced);

    SECTION("an unknown value that matters leaves the outcome open") {
        trace.cycles[0].values[d.step] = TraceValue::unknownReal();
        CHECK(d.replay(d.ts.properties[0], trace) == FloatReplay::NotRun);
    }
    SECTION("an unknown value that does not matter is ignored") {
        trace.cycles[1].values[d.step] = TraceValue::unknownReal();
        CHECK(d.replay(d.ts.properties[0], trace) == FloatReplay::Reproduced);
    }
}

TEST_CASE("Replay rounds irrational numbers to the nearest double", "[replay]") {
    Integrator d(nullptr);
    auto trace = d.trace(1);
    const std::string root = "(root-obj (+ (^ x 2) (- 2)) 2)"; // the square root of 2
    trace.cycles[0].values[d.x] = TraceValue::real(root, 1.4142135623730951);
    const auto w = d.ts.ref(d.w);
    const auto square = mkExpr(Op::Mul, Sort::real(), {w, w});
    using enum Property::Kind;

    // The square is exactly 2 in the proof, and 2.0000000000000004 in a simulator.
    CHECK(d.replay(d.property(Assert, cmp(Op::Ne, square, mkReal("2.0"))), trace) ==
          FloatReplay::NotReproduced);
    CHECK(d.replay(d.property(Cover, cmp(Op::Eq, square, mkReal("2.0"))), trace) ==
          FloatReplay::NotReproduced);
    CHECK(d.replay(d.property(Assert, cmp(Op::Lt, square, mkReal("1.9"))), trace) ==
          FloatReplay::Reproduced);
    CHECK(d.replay(d.property(Cover, cmp(Op::Gt, w, mkReal("1.4142"))), trace) ==
          FloatReplay::Reproduced);

    // No double is near enough to one of these.
    for (const double approx : {std::numeric_limits<double>::infinity(),
                                -std::numeric_limits<double>::infinity(),
                                std::numeric_limits<double>::quiet_NaN()}) {
        trace.cycles[0].values[d.x] = TraceValue::real(root, approx);
        CHECK(d.replay(d.property(Assert, cmp(Op::Lt, square, mkReal("1.9"))), trace) ==
              FloatReplay::NotRun);
    }
}

TEST_CASE("Replay finds the signals of a trace by name", "[replay]") {
    Integrator source(nullptr);
    const auto& p = source.property(Property::Kind::Cover,
                                    cmp(Op::Eq, source.ts.ref(source.w), mkReal("5.1")));
    TransitionSystem proven; // the same registers and inputs under other ids
    proven.addSignal({.name = "x", .sort = Sort::real(), .kind = SignalKind::State});
    proven.addSignal({.name = "step", .sort = Sort::real(), .kind = SignalKind::Input});
    const TraceCycle row{0, {TraceValue::real("5", 5.0), TraceValue::real("1/10", 0.1)}};
    const Counterexample trace{.failCycle = 1, .cycles = {row, row}};
    CHECK(FloatReplayer(source.ts, proven).replay(p, trace) == FloatReplay::Reproduced);
}

TEST_CASE("Replay annotates a report", "[replay]") {
    Integrator d(mkReal("0.0"));
    d.property(Property::Kind::Assert, cmp(Op::Lt, d.ts.ref(d.w), mkReal("1.0")));
    CheckReport report;
    report.results.push_back({.name = "p", .status = CheckStatus::Fail});
    CHECK_FALSE(needsFloatReplay(d.ts, report)); // no trace

    report.results[0].cex = d.trace(11);
    REQUIRE(needsFloatReplay(d.ts, report));
    CHECK_FALSE(needsFloatReplay(TransitionSystem{}, report)); // no reals
    FloatReplayer(d.ts, d.ts).annotate(report);
    CHECK(report.results[0].cex->floatReplay == FloatReplay::NotReproduced);
    CHECK(report.results[0].status == CheckStatus::Fail); // the verdict is about exact numbers
    REQUIRE(report.warnings.size() == 1);
    CHECK(report.warnings[0].starts_with("p: "));
}
