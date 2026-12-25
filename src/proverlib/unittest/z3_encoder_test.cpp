// SPDX-License-Identifier: MIT
// Unit tests for the values that the encoder computes itself. That the engines still give the
// right verdicts is tested against exhaustive search (tests/engine_oracle_test.cpp).

#include "z3_encoder.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm;
using namespace formalrnm::ir;
using formalrnm::prover::Z3TsEncoder;

namespace {

/// A counter, a wire that reads it before it is declared, a register that follows an input, and
/// one that starts with an arbitrary value.
struct Fixture {
    Fixture() {
        const auto sort = Sort::bv(4);
        wire = ts.addSignal({.name = "wire", .sort = sort, .kind = SignalKind::Wire});
        counter = ts.addSignal({.name = "counter", .sort = sort, .kind = SignalKind::State});
        in = ts.addSignal({.name = "in", .sort = sort});
        follower = ts.addSignal({.name = "follower", .sort = sort, .kind = SignalKind::State});
        free = ts.addSignal({.name = "free", .sort = sort, .kind = SignalKind::State});
        ts.signals[wire].def = mkExpr(Op::Add, sort, {ts.ref(counter), mkBV(5, 4)});
        ts.signals[counter].init = mkBV(1, 4);
        ts.signals[counter].next = mkExpr(Op::Add, sort, {ts.ref(counter), mkBV(1, 4)});
        ts.signals[follower].init = mkBV(0, 4);
        ts.signals[follower].next = ts.ref(in);
    }

    TransitionSystem ts;
    SignalId wire = 0;
    SignalId counter = 0;
    SignalId in = 0;
    SignalId follower = 0;
    SignalId free = 0;
    z3::context ctx;
};

} // namespace

TEST_CASE_METHOD(Fixture, "the encoder computes signals that depend on nothing", "[encoder]") {
    Z3TsEncoder encoder(ts, ctx);
    z3::solver solver(ctx);
    for (uint32_t t = 0; t < 3; ++t) {
        encoder.assertCycleConstraints(solver, t);
        const z3::expr count = encoder.sigVar(t, counter);
        REQUIRE(count.is_numeral());
        CHECK(count.get_numeral_uint() == t + 1);
        REQUIRE(encoder.sigVar(t, wire).is_numeral());
        CHECK(encoder.sigVar(t, wire).get_numeral_uint() == t + 6);
        for (const auto id : {in, follower, free})
            CHECK_FALSE(encoder.sigVar(t, id).is_numeral());
    }
    CHECK(solver.check() == z3::sat);
}

TEST_CASE_METHOD(Fixture, "the encoder assumes no values without an initial state", "[encoder]") {
    Z3TsEncoder encoder(ts, ctx);
    z3::solver solver(ctx);
    encoder.assertCycleConstraints(solver, 0, /*constrainInit=*/false);
    encoder.assertCycleConstraints(solver, 1, /*constrainInit=*/false);
    CHECK_FALSE(encoder.sigVar(1, counter).is_numeral());
    solver.add(encoder.sigVar(1, wire) == 0);
    CHECK(solver.check() == z3::sat);
}

TEST_CASE_METHOD(Fixture, "the encoder keeps symbols that are in use", "[encoder]") {
    Z3TsEncoder encoder(ts, ctx);
    z3::solver solver(ctx);
    const z3::expr count = encoder.sigVar(0, counter);
    solver.add(count == 7);
    encoder.assertCycleConstraints(solver, 0);
    CHECK(solver.check() == z3::unsat); // the initial value is 1
}
