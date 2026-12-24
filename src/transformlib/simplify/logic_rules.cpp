// SPDX-License-Identifier: MIT
#include "expr_rules.hpp"
#include "ir_simplify.hpp"

#include <utility>

namespace formalrnm::ir {

ExprPtr IrSimplifier::simplifyLogNot(const ExprPtr& a) {
    if (auto c = a->constBool())
        return interner_.makeBV(*c ? 0 : 1, 1);
    if (a->op == Op::LogNot && a->args.size() == 1 && a->args[0]->sort == Sort::boolean())
        return a->args[0];
    return interner_.make(Op::LogNot, Sort::boolean(), {a});
}

ExprPtr IrSimplifier::simplifyLogAnd(const ExprPtr& l, const ExprPtr& r) {
    if (auto c = l->constBool())
        return *c ? r : makeBool(false);
    if (auto c = r->constBool())
        return *c ? l : makeBool(false);
    if (l == r)
        return l;
    return interner_.make(Op::LogAnd, Sort::boolean(), {l, r});
}

ExprPtr IrSimplifier::simplifyLogOr(const ExprPtr& l, const ExprPtr& r) {
    if (auto c = l->constBool())
        return *c ? makeBool(true) : r;
    if (auto c = r->constBool())
        return *c ? makeBool(true) : l;
    if (l == r)
        return l;
    return interner_.make(Op::LogOr, Sort::boolean(), {l, r});
}

ExprPtr IrSimplifier::simplifyIte(Sort sort, ExprPtr c, ExprPtr t, ExprPtr f) {
    if (auto k = c->constBool())
        return *k ? t : f;
    if (c->op == Op::LogNot && c->args.size() == 1 && c->args[0]->sort == Sort::boolean()) {
        c = c->args[0];
        std::swap(t, f);
    }
    if (t == f)
        return t;
    if (t->op == Op::Ite && t->args[0] == c)
        t = t->args[1];
    if (f->op == Op::Ite && f->args[0] == c)
        f = f->args[2];
    if (isCondAtom(c)) {
        t = pruneNestedIte(t, c, true, 4);
        f = pruneNestedIte(f, c, false, 4);
    }
    if (t == f)
        return t;
    if (c->sort == Sort::boolean() && sort == Sort::boolean()) {
        auto tb = t->constBool();
        auto fb = f->constBool();
        if (tb && fb) {
            if (*tb && !*fb)
                return c;
            if (!*tb && *fb)
                return simplifyLogNot(c);
        }
    }

    /// Lets the shared rules build simplified, interned nodes.
    struct Builder {
        IrSimplifier& s;
        const Sort& sort;
        bool sameCond(const ExprPtr& a, const ExprPtr& b) const { return a == b; }
        ExprPtr ite(ExprPtr c, ExprPtr t, ExprPtr f) {
            return s.simplifyIte(sort, std::move(c), std::move(t), std::move(f));
        }
        ExprPtr node(Op op, const Sort& nodeSort, const std::vector<ExprPtr>& args) {
            return s.simplifyNode(op, nodeSort, args);
        }
        ExprPtr zero(const Sort& s0) { return s.makeZero(s0); }
    } builder{*this, sort};

    if (auto e = rules::splitOnSharedGuard(builder, c, t, f))
        return e;
    if (auto e = rules::factorAccumulator(builder, sort, c, t, f))
        return e;
    return interner_.make(Op::Ite, sort, {std::move(c), std::move(t), std::move(f)});
}

/// Replaces `cond` by its assumed value in the top `depthLimit` levels of `e`.
ExprPtr IrSimplifier::pruneNestedIte(const ExprPtr& e, const ExprPtr& cond, bool assumedVal,
                                     int depthLimit) {
    if (!e || depthLimit <= 0)
        return e;
    if (e == cond)
        return makeBool(assumedVal);
    if (e->op == Op::Ite && e->args.size() == 3 && e->args[0] == cond)
        return pruneNestedIte(assumedVal ? e->args[1] : e->args[2], cond, assumedVal, depthLimit);
    if (e->args.empty())
        return e;

    bool changed = false;
    std::vector<ExprPtr> newArgs;
    newArgs.reserve(e->args.size());
    for (const auto& a : e->args) {
        ExprPtr na = pruneNestedIte(a, cond, assumedVal, depthLimit - 1);
        if (na != a)
            changed = true;
        newArgs.push_back(std::move(na));
    }
    if (!changed)
        return e;
    return simplifyNode(e->op, e->sort, newArgs, e->payload);
}

} // namespace formalrnm::ir
