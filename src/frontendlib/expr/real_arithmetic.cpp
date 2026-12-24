// SPDX-License-Identifier: MIT
#include "real_arithmetic.hpp"

#include "cond_alias.hpp"
#include "rational.hpp"
#include "real_literal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace formalrnm::frontend {

namespace {

constexpr size_t kMaxConstIteDistributeNodes = 128;
constexpr size_t kMaxSymIteDistributeNodes = 16;

bool isComparison(ir::Op op) {
    switch (op) {
        case ir::Op::Eq:
        case ir::Op::Ne:
        case ir::Op::Lt:
        case ir::Op::Le:
        case ir::Op::Gt:
        case ir::Op::Ge: return true;
        default: return false;
    }
}

/// The outcome of a comparison, given the sign of `l - r`.
ir::ExprPtr comparisonResult(ir::Op op, int diff) {
    bool res = false;
    switch (op) {
        case ir::Op::Eq: res = diff == 0; break;
        case ir::Op::Ne: res = diff != 0; break;
        case ir::Op::Lt: res = diff < 0; break;
        case ir::Op::Le: res = diff <= 0; break;
        case ir::Op::Gt: res = diff > 0; break;
        default: res = diff >= 0; break;
    }
    return res ? ir::mkTrue() : ir::mkFalse();
}

bool isArithmetic(ir::Op op) {
    return op == ir::Op::Add || op == ir::Op::Sub || op == ir::Op::Mul || op == ir::Op::Div;
}

/// Sign of a decimal literal that is too large for exact 64-bit arithmetic.
std::optional<int> signOfDecimal(const std::string& s) {
    if (s.empty())
        return std::nullopt;
    size_t pos = 0;
    bool neg = false;
    if (s[pos] == '-') {
        neg = true;
        ++pos;
    } else if (s[pos] == '+') {
        ++pos;
    }
    bool anyNonZero = false;
    bool anyDigit = false;
    for (; pos < s.size(); ++pos) {
        char c = s[pos];
        if (c == 'e' || c == 'E')
            break;
        if (c >= '1' && c <= '9') {
            anyNonZero = true;
            anyDigit = true;
        } else if (c == '0') {
            anyDigit = true;
        } else if (c != '.') {
            return std::nullopt;
        }
    }
    if (!anyDigit)
        return std::nullopt;
    if (!anyNonZero)
        return 0;
    return neg ? -1 : 1;
}

/// Facts about Real expressions without signals. Shared subexpressions are examined once: a loop
/// over constants (`x = x * x`) builds expressions of exponential size as a tree.
class ConstReals {
public:
    bool isConst(const ir::ExprPtr& e) {
        if (!e || !e->sort.isReal())
            return false;
        if (e->op == ir::Op::ConstReal)
            return true;
        if (e->op != ir::Op::Neg && !isArithmetic(e->op))
            return false;
        const auto [it, inserted] = isConst_.try_emplace(e.get(), true);
        if (!inserted)
            return it->second;
        const bool res = std::all_of(e->args.begin(), e->args.end(),
                                     [&](const ir::ExprPtr& a) { return isConst(a); });
        return isConst_[e.get()] = res;
    }

    /// Exact sign (-1, 0, +1), or nullopt if it takes more than the signs of the operands.
    std::optional<int> sign(const ir::ExprPtr& e) {
        if (!e || !e->sort.isReal())
            return std::nullopt;
        if (e->op == ir::Op::ConstReal) {
            if (auto r = ir::parseSmallReal(e->text()))
                return (r->num > 0) ? 1 : (r->num < 0 ? -1 : 0);
            return signOfDecimal(e->text());
        }
        if (e->op != ir::Op::Neg && !isArithmetic(e->op))
            return std::nullopt;
        if (auto it = sign_.find(e.get()); it != sign_.end())
            return it->second;
        const auto res = signOfOperation(*e);
        sign_.emplace(e.get(), res);
        return res;
    }

private:
    std::optional<int> signOfOperation(const ir::Expr& e) {
        const auto a = sign(e.args[0]);
        if (!a)
            return std::nullopt;
        if (e.op == ir::Op::Neg)
            return -*a;
        const auto b = sign(e.args[1]);
        if (!b)
            return std::nullopt;
        switch (e.op) {
            case ir::Op::Add:
                if (*a == 0)
                    return b;
                return *b == 0 || *a == *b ? a : std::nullopt;
            case ir::Op::Mul: return *a * *b;
            case ir::Op::Div: return *b != 0 ? std::optional<int>(*a * *b) : std::nullopt;
            default: return std::nullopt;
        }
    }

    std::unordered_map<const ir::Expr*, bool> isConst_;
    std::unordered_map<const ir::Expr*, std::optional<int>> sign_;
};

/// The part of a bounded if-then-else tree that counts towards its limit.
class IteTreeCheck {
public:
    IteTreeCheck(bool requireConstLeaves, size_t maxNodes) :
        requireConstLeaves_(requireConstLeaves), maxNodes_(maxNodes) {}

    bool accepts(const ir::ExprPtr& e) {
        if (!e)
            return false;
        if (e->op != ir::Op::Ite)
            return !requireConstLeaves_ || consts_.isConst(e);
        if (!seen_.insert(e.get()).second)
            return true;
        return seen_.size() <= maxNodes_ && accepts(e->args[1]) && accepts(e->args[2]);
    }

private:
    bool requireConstLeaves_;
    size_t maxNodes_;
    std::unordered_set<const ir::Expr*> seen_;
    ConstReals consts_;
};

bool isConstLeafTree(const ir::ExprPtr& e) {
    return e->op == ir::Op::Ite &&
           IteTreeCheck(/*requireConstLeaves=*/true, kMaxConstIteDistributeNodes).accepts(e);
}

bool isSmallTree(const ir::ExprPtr& e) {
    return e->op == ir::Op::Ite &&
           IteTreeCheck(/*requireConstLeaves=*/false, kMaxSymIteDistributeNodes).accepts(e);
}

std::optional<ir::SmallRat> smallConst(const ir::ExprPtr& e) {
    return e->op == ir::Op::ConstReal ? ir::parseSmallReal(e->text()) : std::nullopt;
}

bool isOne(const ir::ExprPtr& e) {
    const auto v = smallConst(e);
    return v && v->num == 1 && v->den == 1;
}

/// Folds an operation on two literals, or returns null if it is not exact in 64 bits.
ir::ExprPtr foldConstants(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r) {
    const auto a = smallConst(l);
    const auto b = smallConst(r);
    if (!a || !b)
        return nullptr;
    if (isComparison(op)) {
        const auto c = ir::cmpSmallRat(*a, *b);
        return c ? comparisonResult(op, *c) : nullptr;
    }
    std::optional<ir::SmallRat> folded;
    switch (op) {
        case ir::Op::Add: folded = ir::addSmallRat(*a, *b); break;
        case ir::Op::Sub: folded = ir::subSmallRat(*a, *b); break;
        case ir::Op::Mul: folded = ir::mulSmallRat(*a, *b); break;
        case ir::Op::Div: folded = ir::divSmallRat(*a, *b); break; // nullopt if b == 0
        default: break;
    }
    return folded ? ir::mkReal(ir::formatSmallRat(*folded)) : nullptr;
}

/// Applies one operation to every leaf of an if-then-else tree. Shared subtrees and equal literal
/// leaves are visited once.
class IteDistributor {
public:
    IteDistributor(const ir::TransitionSystem& ts, ir::Op op, ir::ExprPtr other, bool treeIsLeft) :
        ts_(ts), op_(op), other_(std::move(other)), treeIsLeft_(treeIsLeft) {}

    ir::ExprPtr run(const ir::ExprPtr& tree) {
        if (tree->op != ir::Op::Ite)
            return leaf(tree);
        if (auto it = memo_.find(tree.get()); it != memo_.end())
            return it->second;
        ir::ExprPtr cond = peelWireAlias(ts_, tree->args[0]);
        ir::ExprPtr t = run(tree->args[1]);
        ir::ExprPtr f = run(tree->args[2]);
        ir::ExprPtr res = ir::mkIte(std::move(cond), std::move(t), std::move(f));
        memo_.emplace(tree.get(), res);
        return res;
    }

private:
    ir::ExprPtr leaf(const ir::ExprPtr& e) {
        auto apply = [&] {
            const RealArithmetic real(ts_);
            return treeIsLeft_ ? real.build(op_, e, other_) : real.build(op_, other_, e);
        };
        if (e->op != ir::Op::ConstReal)
            return apply();
        if (auto it = constLeaves_.find(e->text()); it != constLeaves_.end())
            return it->second;
        ir::ExprPtr res = apply();
        constLeaves_.emplace(e->text(), res);
        return res;
    }

    const ir::TransitionSystem& ts_;
    ir::Op op_;
    ir::ExprPtr other_;
    bool treeIsLeft_;
    std::unordered_map<const ir::Expr*, ir::ExprPtr> memo_;
    std::unordered_map<std::string, ir::ExprPtr> constLeaves_;
};

} // namespace

bool RealArithmetic::supports(ir::Op op) {
    return isArithmetic(op) || isComparison(op);
}

ir::ExprPtr RealArithmetic::buildRounded(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r) {
    const ir::Sort sort = isComparison(op) ? ir::Sort::boolean() : ir::Sort::real();
    const auto a = l->op == ir::Op::ConstReal ? ir::parseDouble(l->text()) : std::nullopt;
    const auto b = r->op == ir::Op::ConstReal ? ir::parseDouble(r->text()) : std::nullopt;
    if (a && b) {
        if (isComparison(op))
            return comparisonResult(op, *a < *b ? -1 : (*a > *b ? 1 : 0));
        double value = 0.0;
        switch (op) {
            case ir::Op::Add: value = *a + *b; break;
            case ir::Op::Sub: value = *a - *b; break;
            case ir::Op::Mul: value = *a * *b; break;
            default: value = *a / *b; break;
        }
        if (std::isfinite(value)) // infinities have no literal
            return ir::mkReal(exactRealText(value));
    }
    return ir::mkExpr(op, sort, {l, r});
}

ir::ExprPtr RealArithmetic::build(ir::Op op, const ir::ExprPtr& l, const ir::ExprPtr& r) const {
    if (ts_.floatingPoint)
        return buildRounded(op, l, r);
    if (auto folded = foldConstants(op, l, r))
        return folded;

    ConstReals consts;
    const auto ls = consts.sign(l);
    const auto rs = consts.sign(r);
    const bool lZero = ls && *ls == 0;
    const bool rZero = rs && *rs == 0;

    switch (op) {
        case ir::Op::Add:
            if (lZero)
                return r;
            if (rZero)
                return l;
            break;
        case ir::Op::Sub:
            if (rZero)
                return l;
            if (l == r)
                return ir::mkReal("0.0");
            break;
        case ir::Op::Mul:
            if (lZero || rZero)
                return ir::mkReal("0.0");
            if (isOne(l))
                return r;
            if (isOne(r))
                return l;
            // `(x * c1) * c2 -> x * (c1 * c2)`
            if (l->op == ir::Op::Mul && l->args.size() == 2 && r->op == ir::Op::ConstReal) {
                const size_t c = l->args[1]->op == ir::Op::ConstReal ? 1 : 0;
                const auto c1 = smallConst(l->args[c]);
                const auto c2 = smallConst(r);
                if (const auto prod = c1 && c2 ? ir::mulSmallRat(*c1, *c2) : std::nullopt)
                    return build(op, l->args[1 - c], ir::mkReal(ir::formatSmallRat(*prod)));
            }
            break;
        case ir::Op::Div:
            if (lZero && rs && !rZero)
                return ir::mkReal("0.0");
            if (const auto divisor = smallConst(r); divisor && divisor->num != 0) {
                if (isOne(r))
                    return l;
                if (const auto inv = ir::divSmallRat(ir::SmallRat{1, 1}, *divisor))
                    return build(ir::Op::Mul, l, ir::mkReal(ir::formatSmallRat(*inv)));
            }
            break;
        default:
            // Two signs decide a comparison if one operand is 0 (`R_i > 0.0`, `g_sum > 0.0`).
            if (ls && rs && (lZero || rZero))
                return comparisonResult(op, *ls - *rs);
            break;
    }

    if (auto res = mergeOrDistributeIte(op, l, r))
        return res;
    return ir::mkExpr(op, isComparison(op) ? ir::Sort::boolean() : ir::Sort::real(), {l, r});
}

ir::ExprPtr RealArithmetic::mergeOrDistributeIte(ir::Op op, const ir::ExprPtr& l,
                                                 const ir::ExprPtr& r) const {
    const bool lIte = l->op == ir::Op::Ite;
    const bool rIte = r->op == ir::Op::Ite;

    // Merge two ITEs with the same condition (or pass-through wire alias of it).
    if (lIte && rIte && sameCondViaAliases(ts_, l->args[0], r->args[0])) {
        ir::ExprPtr t = build(op, l->args[1], r->args[1]);
        ir::ExprPtr f = build(op, l->args[2], r->args[2]);
        return ir::mkIte(peelWireAlias(ts_, l->args[0]), std::move(t), std::move(f));
    }

    auto intoLeft = [&] { return IteDistributor(ts_, op, r, /*treeIsLeft=*/true).run(l); };
    auto intoRight = [&] { return IteDistributor(ts_, op, l, /*treeIsLeft=*/false).run(r); };
    ConstReals consts;

    // Distribute a constant operand into a bounded tree.
    if (lIte && consts.isConst(r) && (isConstLeafTree(l) || isSmallTree(l)))
        return intoLeft();
    if (rIte && consts.isConst(l) && (isConstLeafTree(r) || isSmallTree(r)))
        return intoRight();

    // Linearize division and multiplication by a tree of constants (`i_sum / g_sum`,
    // `vin * gain_ite`), as in multi-driver EEnet resolution and switched-gain paths.
    if ((op == ir::Op::Div || op == ir::Op::Mul) && isConstLeafTree(r))
        return intoRight();
    if (op == ir::Op::Mul && isConstLeafTree(l))
        return intoLeft();
    return nullptr;
}

} // namespace formalrnm::frontend
