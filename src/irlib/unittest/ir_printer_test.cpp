// SPDX-License-Identifier: MIT
// Unit tests for the text form of IR expressions.

#include "ir.hpp"
#include "ir_printer.hpp"

#include <catch2/catch_test_macros.hpp>

using namespace formalrnm::ir;

namespace {

/// `x` added to itself `times` times: 2^times leaves, but only `times` nodes.
ExprPtr doubled(ExprPtr x, int times) {
    for (int i = 0; i < times; ++i)
        x = mkExpr(Op::Add, x->sort, {x, x});
    return x;
}

} // namespace

TEST_CASE("small expressions are printed in full", "[ir][printer]") {
    TransitionSystem ts;
    const auto x =
        ts.ref(ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input}));
    CHECK(toString(ts, doubled(x, 2)) == "((x + x) + (x + x))");
    CHECK(toString(ts, mkIte(mkExpr(Op::Lt, Sort::boolean(), {x, mkBV(3, 4)}), x,
                             mkExpr(Op::Neg, Sort::bv(4), {x}))) == "((x < 4'b0011) ? x : -(x))");
}

TEST_CASE("shared parts of a huge expression are printed once", "[ir][printer]") {
    TransitionSystem ts;
    const auto x =
        ts.ref(ts.addSignal({.name = "x", .sort = Sort::bv(4), .kind = SignalKind::Input}));
    const std::string text = toString(ts, doubled(x, 200));
    CHECK(text.starts_with("(%1 + %1) where %1 = (%2 + %2), %2 = "));
    CHECK(text.ends_with(" = (((x + x) + (x + x)) + ((x + x) + (x + x)))"));
    CHECK(text.size() < 10'000);
}
