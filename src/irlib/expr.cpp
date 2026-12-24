// SPDX-License-Identifier: MIT
#include "expr.hpp"

#include "expr_rules.hpp"

namespace formalrnm::ir {

ExprPtr mkExpr(Op op, Sort sort, std::vector<ExprPtr> args) {
    auto e = std::make_shared<Expr>();
    e->op = op;
    e->sort = sort;
    e->args = std::move(args);
    return e;
}

ExprPtr mkWithArgs(const Expr& e, std::vector<ExprPtr> args) {
    // Copying `e` as a whole makes GCC 15 warn about the payload (-Wmaybe-uninitialized).
    auto copy = std::make_shared<Expr>();
    copy->op = e.op;
    copy->sort = e.sort;
    copy->args = std::move(args);
    copy->payload = e.payload;
    return copy;
}

ExprPtr mkBV(std::vector<bool> bitsLsbFirst, bool isSigned) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstBV;
    e->sort = Sort::bv(static_cast<uint32_t>(bitsLsbFirst.size()), isSigned);
    e->payload = std::move(bitsLsbFirst);
    return e;
}

ExprPtr mkBV(uint64_t value, uint32_t width, bool isSigned) {
    std::vector<bool> b(width);
    for (uint32_t i = 0; i < width; ++i)
        b[i] = i < 64 && ((value >> i) & 1u);
    return mkBV(std::move(b), isSigned);
}

ExprPtr mkTrue() { return mkBV(1, 1); }
ExprPtr mkFalse() { return mkBV(0, 1); }

ExprPtr mkReal(std::string text) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstReal;
    e->sort = Sort::real();
    e->payload = std::move(text);
    return e;
}

ExprPtr mkVar(SignalId id, Sort sort) {
    auto e = std::make_shared<Expr>();
    e->op = Op::Var;
    e->sort = sort;
    e->payload = id;
    return e;
}

ExprPtr mkExtract(ExprPtr a, uint32_t hi, uint32_t lo) {
    if (a && a->sort.isBV() && lo <= hi && hi < a->sort.width) {
        if (lo == 0 && hi + 1 == a->sort.width && !a->sort.isSigned)
            return a;
        if (a->op == Op::Extract && a->args.size() == 1)
            return mkExtract(a->args[0], a->lo() + hi, a->lo() + lo);
        if (a->op == Op::Concat) {
            auto pieces = rules::sliceConcat(*a, hi, lo, mkExtract);
            if (pieces.size() == 1)
                return pieces[0];
            if (!pieces.empty())
                return mkExpr(Op::Concat, Sort::bv(hi - lo + 1, false), std::move(pieces));
        }
    }
    auto e = std::make_shared<Expr>();
    e->op = Op::Extract;
    e->sort = Sort::bv(hi - lo + 1, false);
    e->args = {std::move(a)};
    e->payload = SliceRange{hi, lo};
    return e;
}

ExprPtr mkNot(ExprPtr a) {
    if (auto c = a->constBool())
        return *c ? mkFalse() : mkTrue();
    return mkExpr(Op::LogNot, Sort::boolean(), {std::move(a)});
}

ExprPtr mkAnd(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? b : mkFalse();
    if (auto c = b->constBool())
        return *c ? a : mkFalse();
    return mkExpr(Op::LogAnd, Sort::boolean(), {std::move(a), std::move(b)});
}

ExprPtr mkOr(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? mkTrue() : b;
    if (auto c = b->constBool())
        return *c ? mkTrue() : a;
    return mkExpr(Op::LogOr, Sort::boolean(), {std::move(a), std::move(b)});
}

ExprPtr mkImplies(ExprPtr a, ExprPtr b) { return mkOr(mkNot(std::move(a)), std::move(b)); }

bool exprSameCond(const ExprPtr& a, const ExprPtr& b) {
    if (a == b)
        return true;
    if (!a || !b || a->op != b->op || a->sort != b->sort)
        return false;
    if (a->op == Op::Var)
        return a->var() == b->var();
    if (a->op == Op::LogNot && a->args.size() == 1 && b->args.size() == 1)
        return exprSameCond(a->args[0], b->args[0]);
    if (a->op == Op::Extract && a->args.size() == 1 && b->args.size() == 1)
        return a->slice() == b->slice() && exprSameCond(a->args[0], b->args[0]);
    return false;
}

bool isCondAtom(const ExprPtr& e) {
    if (!e || e->sort != Sort::boolean())
        return false;
    return e->op == Op::Var ||
           (e->op == Op::Extract && e->args.size() == 1 && e->args[0]->op == Op::Var);
}

namespace {

/// Lets the shared if-then-else rules build plain nodes.
struct PlainBuilder {
    bool sameCond(const ExprPtr& a, const ExprPtr& b) const { return exprSameCond(a, b); }
    ExprPtr ite(ExprPtr c, ExprPtr t, ExprPtr f) const {
        return mkIte(std::move(c), std::move(t), std::move(f));
    }
    ExprPtr node(Op op, Sort sort, std::vector<ExprPtr> args) const {
        return mkExpr(op, sort, std::move(args));
    }
    ExprPtr zero(const Sort& s) const {
        return s.isReal() ? mkReal("0.0") : mkBV(0, s.width, s.isSigned);
    }
};

} // namespace

ExprPtr mkIte(ExprPtr c, ExprPtr t, ExprPtr f) {
    if (t == f)
        return t;
    if (auto k = c->constBool())
        return *k ? t : f;
    if (c->op == Op::LogNot && c->args.size() == 1 && c->args[0]->sort == Sort::boolean()) {
        c = c->args[0];
        std::swap(t, f);
    }
    if (t->op == Op::Ite && exprSameCond(t->args[0], c))
        t = t->args[1];
    if (f->op == Op::Ite && exprSameCond(f->args[0], c))
        f = f->args[2];
    if (t == f)
        return t;
    if (c->sort == Sort::boolean()) {
        auto tb = t->constBool();
        auto fb = f->constBool();
        if (tb && fb) {
            if (*tb && !*fb)
                return c;
            if (!*tb && *fb)
                return mkNot(std::move(c));
        }
    }

    const Sort sort = t->sort;
    PlainBuilder builder;
    if (auto e = rules::splitOnSharedGuard(builder, c, t, f))
        return e;
    if (auto e = rules::factorAccumulator(builder, sort, c, t, f))
        return e;
    return mkExpr(Op::Ite, sort, {std::move(c), std::move(t), std::move(f)});
}

} // namespace formalrnm::ir
