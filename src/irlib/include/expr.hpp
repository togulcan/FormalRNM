// SPDX-License-Identifier: MIT
//
// IR expressions, operators, and builder helpers.
#pragma once

#include "sort.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace formalrnm::ir {

using SignalId = uint32_t;

enum class Op : uint8_t {
    // Leaves
    ConstBV,   ///< `bits()` holds the value, LSB first.
    ConstReal, ///< `text()` holds an exact decimal or rational ("2.52", "1/3").
    Var,       ///< Reference to signal `var()` in the current cycle.

    // Unary
    BitNot,
    Neg,
    LogNot, ///< 1-bit result.
    RedAnd, ///< 1-bit result.
    RedOr,  ///< 1-bit result.
    RedXor, ///< 1-bit result.

    // Binary arithmetic / bitwise (same sort in, same sort out)
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    BitAnd,
    BitOr,
    BitXor,
    Shl,
    LShr,
    AShr,

    // Comparisons (operands share a sort; 1-bit result). Signedness for
    // bit-vectors comes from the operand sort.
    Eq,
    Ne,
    Lt,
    Le,
    Gt,
    Ge,

    // Logical (operands are 1-bit; 1-bit result)
    LogAnd,
    LogOr,

    // Structural
    Ite,     ///< args = {cond(1-bit), then, else}
    Concat,  ///< args MSB first
    Extract, ///< bits [hi():lo()] of args[0]
    ZExt,    ///< zero-extend / truncate to `sort.width`
    SExt,    ///< sign-extend / truncate to `sort.width`

    // Domain bridges (the heart of mixed-signal)
    IntToReal,      ///< $itor / implicit int->real (signedness from operand)
    RealToIntRound, ///< implicit real->int: round half away from zero
    RealToIntTrunc, ///< $rtoi: truncate toward zero
};

struct SliceRange {
    uint32_t hi = 0;
    uint32_t lo = 0;
    bool operator==(const SliceRange&) const = default;
};

struct Expr;
using ExprPtr = std::shared_ptr<const Expr>;

struct Expr {
    using Payload =
        std::variant<std::monostate, std::vector<bool>, std::string, SignalId, SliceRange>;

    Op op;
    Sort sort;
    std::vector<ExprPtr> args;
    Payload payload;

    bool isConst() const { return op == Op::ConstBV || op == Op::ConstReal; }

    const std::vector<bool>& bits() const { return std::get<std::vector<bool>>(payload); }
    const std::string& text() const { return std::get<std::string>(payload); }
    SignalId var() const { return std::get<SignalId>(payload); }
    SliceRange slice() const { return std::get<SliceRange>(payload); }
    uint32_t hi() const { return std::get<SliceRange>(payload).hi; }
    uint32_t lo() const { return std::get<SliceRange>(payload).lo; }

    /// For 1-bit ConstBV: returns its truth value.
    std::optional<bool> constBool() const {
        if (op == Op::ConstBV) {
            const auto& b = bits();
            if (b.size() == 1)
                return b[0];
        }
        return std::nullopt;
    }
};

// --- Builders -------------------------------------------------------------

inline ExprPtr mkExpr(Op op, Sort sort, std::vector<ExprPtr> args = {}) {
    auto e = std::make_shared<Expr>();
    e->op = op;
    e->sort = sort;
    e->args = std::move(args);
    return e;
}

inline ExprPtr mkBV(std::vector<bool> bitsLsbFirst, bool isSigned = false) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstBV;
    e->sort = Sort::bv(static_cast<uint32_t>(bitsLsbFirst.size()), isSigned);
    e->payload = std::move(bitsLsbFirst);
    return e;
}

inline ExprPtr mkBV(uint64_t value, uint32_t width, bool isSigned = false) {
    std::vector<bool> b(width);
    for (uint32_t i = 0; i < width; ++i)
        b[i] = i < 64 && ((value >> i) & 1u);
    return mkBV(std::move(b), isSigned);
}

inline ExprPtr mkTrue() { return mkBV(1, 1); }
inline ExprPtr mkFalse() { return mkBV(0, 1); }

inline ExprPtr mkReal(std::string text) {
    auto e = std::make_shared<Expr>();
    e->op = Op::ConstReal;
    e->sort = Sort::real();
    e->payload = std::move(text);
    return e;
}

inline ExprPtr mkVar(SignalId id, Sort sort) {
    auto e = std::make_shared<Expr>();
    e->op = Op::Var;
    e->sort = sort;
    e->payload = id;
    return e;
}

inline ExprPtr mkExtract(ExprPtr a, uint32_t hi, uint32_t lo) {
    if (a && a->sort.isBV() && lo <= hi && hi < a->sort.width) {
        if (lo == 0 && hi + 1 == a->sort.width && !a->sort.isSigned)
            return a;
        if (a->op == Op::Extract && a->args.size() == 1)
            return mkExtract(a->args[0], a->lo() + hi, a->lo() + lo);
        if (a->op == Op::Concat && !a->args.empty()) {
            std::vector<ExprPtr> pieces;
            uint32_t curHi = a->sort.width;
            for (const auto& part : a->args) {
                uint32_t pw = part->sort.width;
                if (pw == 0 || curHi < pw)
                    break;
                uint32_t partLo = curHi - pw;
                uint32_t partHi = curHi - 1;
                curHi = partLo;
                if (partHi < lo || partLo > hi)
                    continue;
                uint32_t subLo = (lo > partLo) ? (lo - partLo) : 0;
                uint32_t subHi = (hi < partHi) ? (hi - partLo) : (pw - 1);
                pieces.push_back(mkExtract(part, subHi, subLo));
            }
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

inline ExprPtr mkNot(ExprPtr a) {
    if (auto c = a->constBool())
        return *c ? mkFalse() : mkTrue();
    return mkExpr(Op::LogNot, Sort::boolean(), {std::move(a)});
}

inline ExprPtr mkAnd(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? b : mkFalse();
    if (auto c = b->constBool())
        return *c ? a : mkFalse();
    return mkExpr(Op::LogAnd, Sort::boolean(), {std::move(a), std::move(b)});
}

inline ExprPtr mkOr(ExprPtr a, ExprPtr b) {
    if (auto c = a->constBool())
        return *c ? mkTrue() : b;
    if (auto c = b->constBool())
        return *c ? mkTrue() : a;
    return mkExpr(Op::LogOr, Sort::boolean(), {std::move(a), std::move(b)});
}

inline ExprPtr mkImplies(ExprPtr a, ExprPtr b) { return mkOr(mkNot(std::move(a)), std::move(b)); }

inline bool exprSameCond(const ExprPtr& a, const ExprPtr& b) {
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

inline ExprPtr mkIte(ExprPtr c, ExprPtr t, ExprPtr f) {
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

    // Reduce `ite(cond_tree(cc), ite(cc, t1, t2), f)` when the outer boolean
    // condition splits on the exact same guard `cc` as `t`. Eliminates unreachable
    // branches (such as `i_sum / 0.0` under `if (g_sum > 0.0)`).
    if (t->op == Op::Ite) {
        const ExprPtr& cc = t->args[0];
        if (c->op == Op::Ite && exprSameCond(c->args[0], cc)) {
            auto ct = c->args[1]->constBool();
            auto cf = c->args[2]->constBool();
            if (ct && *ct)
                return mkIte(cc, t->args[1], mkIte(c->args[2], t->args[2], f));
            if (cf && *cf)
                return mkIte(cc, mkIte(c->args[1], t->args[1], f), t->args[2]);
            if (cf && !*cf)
                return mkIte(cc, mkIte(c->args[1], t->args[1], f), f);
            if (ct && !*ct)
                return mkIte(cc, f, mkIte(c->args[2], t->args[2], f));
        } else if (c->op == Op::LogOr && exprSameCond(c->args[0], cc)) {
            return mkIte(cc, t->args[1], mkIte(c->args[1], t->args[2], f));
        } else if (c->op == Op::LogAnd && exprSameCond(c->args[0], cc)) {
            return mkIte(cc, mkIte(c->args[1], t->args[1], f), f);
        }
    }

    // Factor conditional accumulators `ite(c, x + y, x)` -> `x + ite(c, y, 0)` so
    // loop accumulations stay linear instead of nesting `x` exponentially.
    Sort s = t->sort;
    auto mkZero = [&]() -> ExprPtr {
        return s.isReal() ? mkReal("0.0") : mkBV(0, s.width, s.isSigned);
    };
    if (!f->isConst() && (t->op == Op::Add || t->op == Op::Sub) && t->args.size() == 2) {
        if (t->args[0] == f)
            return mkExpr(t->op, s, {f, mkIte(std::move(c), t->args[1], mkZero())});
        if (t->op == Op::Add && t->args[1] == f)
            return mkExpr(Op::Add, s, {f, mkIte(std::move(c), t->args[0], mkZero())});
    }
    if (!t->isConst() && (f->op == Op::Add || f->op == Op::Sub) && f->args.size() == 2) {
        if (f->args[0] == t)
            return mkExpr(f->op, s, {t, mkIte(std::move(c), mkZero(), f->args[1])});
        if (f->op == Op::Add && f->args[1] == t)
            return mkExpr(Op::Add, s, {t, mkIte(std::move(c), mkZero(), f->args[0])});
    }

    return mkExpr(Op::Ite, s, {std::move(c), std::move(t), std::move(f)});
}

} // namespace formalrnm::ir
