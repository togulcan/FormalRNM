// SPDX-License-Identifier: MIT
//
// Rewrite rules shared by the expression builders (`mkIte`, `mkExtract`) and the simplifier.
//
// The two differ in how nodes are created and compared, so each rule takes a `Builder` with:
//   bool sameCond(a, b)          whether two conditions are known to be equal
//   ExprPtr ite(c, t, f)         a simplified if-then-else
//   ExprPtr node(op, sort, args) a simplified node
//   ExprPtr zero(sort)           the constant 0
// A rule returns nullptr if it does not apply.
#pragma once

#include "expr.hpp"

#include <utility>
#include <vector>

namespace formalrnm::ir::rules {

/// The parts of a concatenation that cover its bits [hi:lo], MSB first.
template <typename SliceFn>
std::vector<ExprPtr> sliceConcat(const Expr& concat, uint32_t hi, uint32_t lo, SliceFn&& slice) {
    std::vector<ExprPtr> pieces;
    uint32_t curHi = concat.sort.width;
    for (const auto& part : concat.args) {
        const uint32_t pw = part->sort.width;
        if (pw == 0 || curHi < pw)
            break;
        const uint32_t partLo = curHi - pw;
        const uint32_t partHi = curHi - 1;
        curHi = partLo;
        if (partHi < lo || partLo > hi)
            continue;
        const uint32_t subLo = (lo > partLo) ? (lo - partLo) : 0;
        const uint32_t subHi = (hi < partHi) ? (hi - partLo) : (pw - 1);
        pieces.push_back(slice(part, subHi, subLo));
    }
    return pieces;
}

/// Reduces `ite(cond_tree(g), ite(g, t1, t2), f)`, where the outer condition splits on the guard
/// `g` of its then-branch. Eliminates unreachable branches (such as `i_sum / 0.0` under
/// `if (g_sum > 0.0)`).
template <typename Builder>
ExprPtr splitOnSharedGuard(Builder& b, const ExprPtr& c, const ExprPtr& t, const ExprPtr& f) {
    if (t->op != Op::Ite)
        return nullptr;
    const ExprPtr& g = t->args[0];
    if (c->op == Op::Ite && b.sameCond(c->args[0], g)) {
        const auto ct = c->args[1]->constBool();
        const auto cf = c->args[2]->constBool();
        if (ct && *ct)
            return b.ite(g, t->args[1], b.ite(c->args[2], t->args[2], f));
        if (cf && *cf)
            return b.ite(g, b.ite(c->args[1], t->args[1], f), t->args[2]);
        if (cf && !*cf)
            return b.ite(g, b.ite(c->args[1], t->args[1], f), f);
        if (ct && !*ct)
            return b.ite(g, f, b.ite(c->args[2], t->args[2], f));
    } else if (c->op == Op::LogOr && b.sameCond(c->args[0], g)) {
        return b.ite(g, t->args[1], b.ite(c->args[1], t->args[2], f));
    } else if (c->op == Op::LogAnd && b.sameCond(c->args[0], g)) {
        return b.ite(g, b.ite(c->args[1], t->args[1], f), f);
    }
    return nullptr;
}

/// Factors conditional accumulators `ite(c, x + y, x)` into `x + ite(c, y, 0)`, so that loop
/// accumulations stay linear instead of nesting `x` exponentially.
template <typename Builder>
ExprPtr factorAccumulator(Builder& b, const Sort& sort, const ExprPtr& c, const ExprPtr& t,
                          const ExprPtr& f) {
    // `sum` is one branch and `base` the other; `delta(y)` builds the conditional addend.
    auto factor = [&](const ExprPtr& sum, const ExprPtr& base, auto&& delta) -> ExprPtr {
        if (base->isConst() || (sum->op != Op::Add && sum->op != Op::Sub) || sum->args.size() != 2)
            return nullptr;
        if (sum->args[0] == base)
            return b.node(sum->op, sort, {base, delta(sum->args[1])});
        if (sum->op == Op::Add && sum->args[1] == base)
            return b.node(Op::Add, sort, {base, delta(sum->args[0])});
        return nullptr;
    };
    if (auto e = factor(t, f, [&](const ExprPtr& y) { return b.ite(c, y, b.zero(sort)); }))
        return e;
    return factor(f, t, [&](const ExprPtr& y) { return b.ite(c, b.zero(sort), y); });
}

} // namespace formalrnm::ir::rules
