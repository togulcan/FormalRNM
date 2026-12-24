// SPDX-License-Identifier: MIT
//
// Rules that change the width of an expression: resizing, slicing, and concatenation.
#include "bit_ops.hpp"
#include "expr_rules.hpp"
#include "ir_simplify.hpp"

#include <utility>

namespace formalrnm::ir {

namespace {

/// Operators whose low result bits depend only on the low operand bits.
bool isModularNarrowableOp(Op op) {
    switch (op) {
        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor:
        case Op::BitNot:
        case Op::Neg:
        case Op::Ite:
            return true;
        default:
            return false;
    }
}

} // namespace

/// Truncates or zero-extends `e` to `targetSort`, pushing truncations towards the leaves.
ExprPtr IrSimplifier::narrowBV(const ExprPtr& e, Sort targetSort) {
    if (!e || !e->sort.isBV() || !targetSort.isBV())
        return e;
    const uint32_t tw = targetSort.width;
    const uint32_t sw = e->sort.width;
    if (e->sort == targetSort)
        return e;
    if (tw == sw) {
        if (e->op == Op::ConstBV)
            return interner_.makeBV(e->bits(), targetSort.isSigned);
        if ((e->op == Op::ZExt || e->op == Op::SExt) && e->args.size() == 1)
            return simplifyResize(e->op, targetSort, e->args[0]);
        if ((e->op == Op::RealToIntTrunc || e->op == Op::RealToIntRound) && e->args.size() == 1)
            return interner_.make(e->op, targetSort, {e->args[0]});
        return interner_.make(Op::ZExt, targetSort, {e});
    }
    if (tw > sw) {
        return simplifyResize(Op::ZExt, targetSort, e);
    }

    // Strict narrowing: tw < sw.
    if (e->op == Op::ConstBV)
        return interner_.makeBV(bvResize(e->bits(), tw, false), targetSort.isSigned);

    // `(k mod 2^W) mod 2^w == k mod 2^w`: narrow `$rtoi<32>(r)[w-1:0]` directly to `$rtoi<w>(r)`.
    if ((e->op == Op::RealToIntTrunc || e->op == Op::RealToIntRound) && e->args.size() == 1)
        return interner_.make(e->op, targetSort, {e->args[0]});

    if ((e->op == Op::ZExt || e->op == Op::SExt) && e->args.size() == 1) {
        const ExprPtr& inner = e->args[0];
        if (tw <= inner->sort.width)
            return narrowBV(inner, targetSort);
        return simplifyResize(e->op, targetSort, inner);
    }

    if (e->op == Op::Extract && e->args.size() == 1) {
        ExprPtr ex = simplifyExtract(e->args[0], e->lo() + tw - 1, e->lo());
        return narrowBV(ex, targetSort);
    }

    if (e->op == Op::Concat && !e->args.empty()) {
        ExprPtr ex = simplifyExtract(e, tw - 1, 0);
        return narrowBV(ex, targetSort);
    }

    if (isModularNarrowableOp(e->op)) {
        if (e->op == Op::Ite && e->args.size() == 3) {
            ExprPtr t = narrowBV(e->args[1], targetSort);
            ExprPtr f = narrowBV(e->args[2], targetSort);
            if (t == f)
                return t;
            return simplifyNode(Op::Ite, targetSort, {e->args[0], std::move(t), std::move(f)});
        }
        std::vector<ExprPtr> narrowed;
        narrowed.reserve(e->args.size());
        for (const auto& a : e->args)
            narrowed.push_back(narrowBV(a, targetSort));
        return simplifyNode(e->op, targetSort, narrowed);
    }

    ExprPtr ex = interner_.makeExtract(e, tw - 1, 0);
    if (ex->sort == targetSort)
        return ex;
    return interner_.make(Op::ZExt, targetSort, {std::move(ex)});
}

ExprPtr IrSimplifier::simplifyResize(Op op, Sort targetSort, const ExprPtr& src) {
    if (!src || !src->sort.isBV() || !targetSort.isBV())
        return interner_.make(op, targetSort, {src});

    const uint32_t tw = targetSort.width;
    const uint32_t sw = src->sort.width;

    if (src->sort == targetSort)
        return src;

    if (src->op == Op::ConstBV) {
        bool signExt = (op == Op::SExt) && (tw > sw);
        return interner_.makeBV(bvResize(src->bits(), tw, signExt), targetSort.isSigned);
    }

    // Narrowing ZExt/SExt simply truncates to low tw bits.
    if (tw < sw)
        return narrowBV(src, targetSort);

    // Same-width signedness cast over an inner extension or real->int bridge: collapse directly.
    if (tw == sw) {
        if ((src->op == Op::ZExt || src->op == Op::SExt) && src->args.size() == 1) {
            const ExprPtr& inner = src->args[0];
            if (inner->sort == targetSort)
                return inner;
            if (inner->sort.width <= tw)
                return interner_.make(src->op, targetSort, {inner});
        }
        if ((src->op == Op::RealToIntTrunc || src->op == Op::RealToIntRound) &&
            src->args.size() == 1) {
            return interner_.make(src->op, targetSort, {src->args[0]});
        }
        return interner_.make(Op::ZExt, targetSort, {src});
    }

    // Widening (tw > sw): collapse redundant double extensions of the same kind.
    if (src->op == op && src->args.size() == 1 && src->args[0]->sort.width <= sw)
        return simplifyResize(op, targetSort, src->args[0]);

    // Zero-extending an already zero-extended value with SExt is still zero-extension
    // whenever `src` strictly widened its input (so MSB of `src` is known to be 0).
    if (op == Op::SExt && src->op == Op::ZExt && src->args.size() == 1 &&
        src->args[0]->sort.width < sw) {
        return simplifyResize(Op::ZExt, targetSort, src->args[0]);
    }

    return interner_.make(op, targetSort, {src});
}

ExprPtr IrSimplifier::simplifyExtract(const ExprPtr& src, uint32_t hi, uint32_t lo) {
    if (!src || !src->sort.isBV() || lo > hi || hi >= src->sort.width)
        return interner_.makeExtract(src, hi, lo);

    const uint32_t outW = hi - lo + 1;

    if (lo == 0 && outW == src->sort.width) {
        if (!src->sort.isSigned)
            return src;
        return simplifyResize(Op::ZExt, Sort::bv(outW, false), src);
    }

    if (src->op == Op::ConstBV) {
        std::vector<bool> sub(outW, false);
        for (uint32_t i = 0; i < outW; ++i)
            sub[i] = src->bits()[lo + i];
        return interner_.makeBV(std::move(sub), false);
    }

    if (src->op == Op::Extract && src->args.size() == 1)
        return simplifyExtract(src->args[0], src->lo() + hi, src->lo() + lo);

    if (src->op == Op::Concat && !src->args.empty()) {
        std::vector<ExprPtr> pieces = mergeConstParts(
            rules::sliceConcat(*src, hi, lo, [this](const ExprPtr& part, uint32_t h, uint32_t l) {
                return simplifyExtract(part, h, l);
            }));
        if (pieces.size() == 1)
            return pieces[0];
        return interner_.make(Op::Concat, Sort::bv(outW, false), std::move(pieces));
    }

    // Low-bit extract from ZExt/SExt, RealToInt bridges, or modular ops narrows cleanly.
    if (lo == 0 && (src->op == Op::ZExt || src->op == Op::SExt ||
                    src->op == Op::RealToIntTrunc || src->op == Op::RealToIntRound ||
                    isModularNarrowableOp(src->op))) {
        return narrowBV(src, Sort::bv(outW, false));
    }

    // High-bit extract from ZExt above inner width is known zero.
    if (src->op == Op::ZExt && src->args.size() == 1) {
        uint32_t iw = src->args[0]->sort.width;
        if (lo >= iw)
            return interner_.makeBV(0, outW, false);
        if (hi < iw)
            return simplifyExtract(src->args[0], hi, lo);
    }

    return interner_.makeExtract(src, hi, lo);
}

/// Joins neighbouring constants of a concatenation (parts are MSB first, bits are LSB first).
std::vector<ExprPtr> IrSimplifier::mergeConstParts(std::vector<ExprPtr> parts) {
    std::vector<ExprPtr> merged;
    for (auto& p : parts) {
        if (!merged.empty() && merged.back()->op == Op::ConstBV && p->op == Op::ConstBV) {
            std::vector<bool> combined = p->bits();
            const auto& high = merged.back()->bits();
            combined.insert(combined.end(), high.begin(), high.end());
            merged.back() = interner_.makeBV(std::move(combined), false);
        } else {
            merged.push_back(std::move(p));
        }
    }
    return merged;
}

ExprPtr IrSimplifier::simplifyConcat(Sort sort, const std::vector<ExprPtr>& args) {
    std::vector<ExprPtr> flat;
    for (const auto& a : args) {
        if (a->op == Op::Concat)
            flat.insert(flat.end(), a->args.begin(), a->args.end());
        else
            flat.push_back(a);
    }
    std::vector<ExprPtr> merged = mergeConstParts(std::move(flat));
    if (merged.size() != 1)
        return interner_.make(Op::Concat, sort, std::move(merged));
    if (merged[0]->sort == sort)
        return merged[0];
    if (merged[0]->op == Op::ConstBV)
        return interner_.makeBV(merged[0]->bits(), sort.isSigned);
    return simplifyResize(Op::ZExt, sort, merged[0]);
}

} // namespace formalrnm::ir
