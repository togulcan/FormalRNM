// SPDX-License-Identifier: MIT
#include "const_eval.hpp"
#include "ir_simplify.hpp"

#include <utility>

namespace formalrnm::ir {

namespace {

/// Evaluates a comparison operator, given the three-way order of its operands.
bool compareHolds(Op op, int order) {
    switch (op) {
        case Op::Eq: return order == 0;
        case Op::Ne: return order != 0;
        case Op::Lt: return order < 0;
        case Op::Le: return order <= 0;
        case Op::Gt: return order > 0;
        case Op::Ge: return order >= 0;
        default: return false;
    }
}

/// The order of two constants of the same sort, or nullopt if it is not known exactly.
std::optional<int> constOrder(const ExprPtr& l, const ExprPtr& r) {
    if (areConstBV(l, r))
        return l->sort.isSigned ? bvCmpSigned(l->bits(), r->bits())
                                : bvCmpUnsigned(l->bits(), r->bits());
    const auto a = constRat(l);
    const auto b = constRat(r);
    return a && b ? cmpSmallRat(*a, *b) : std::nullopt;
}

} // namespace

ExprPtr IrSimplifier::simplifyCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs) {
    if (lhs == rhs) // operands are interned
        return makeBool(compareHolds(op, 0));
    if (const auto order = constOrder(lhs, rhs))
        return makeBool(compareHolds(op, *order));
    if (lhs->sort.isBV() && rhs->sort.isBV()) {
        if (auto narrowed = narrowCompare(op, lhs, rhs))
            return narrowed;
    }
    return interner_.make(op, Sort::boolean(), {lhs, rhs});
}

/// Compares in the original width of extended operands: `zext<32>(cnt) < 32'd5` -> `cnt < 4'd5`.
/// Returns nullptr if no narrower comparison is known.
ExprPtr IrSimplifier::narrowCompare(Op op, const ExprPtr& lhs, const ExprPtr& rhs) {
    const bool isSigned = lhs->sort.isSigned;
    if (auto e = narrowCompareWithConst(op, Op::ZExt, lhs, rhs, false))
        return e;
    if (auto e = narrowCompareWithConst(op, Op::ZExt, rhs, lhs, true))
        return e;
    if (isSigned) {
        if (auto e = narrowCompareWithConst(op, Op::SExt, lhs, rhs, false))
            return e;
        if (auto e = narrowCompareWithConst(op, Op::SExt, rhs, lhs, true))
            return e;
    }

    // Both sides are extended in the same way from the same width. Zero extension makes the values
    // non-negative, so an unsigned comparison is right even if the wide one is signed.
    for (const Op ext : {Op::ZExt, Op::SExt}) {
        if (lhs->op != ext || rhs->op != ext || (ext == Op::SExt && !isSigned))
            continue;
        const ExprPtr& l = lhs->args[0];
        const ExprPtr& r = rhs->args[0];
        if (l->sort.width != r->sort.width || l->sort.width >= lhs->sort.width)
            continue;
        const Sort narrow = Sort::bv(l->sort.width, ext == Op::SExt);
        return simplifyCompare(op, narrowBV(l, narrow), narrowBV(r, narrow));
    }
    return nullptr;
}

/// Narrows the comparison of `extension(x)` with a constant. `swapped` tells that the constant is
/// the left operand.
ExprPtr IrSimplifier::narrowCompareWithConst(Op op, Op extension, const ExprPtr& ext,
                                             const ExprPtr& cst, bool swapped) {
    if (ext->op != extension || cst->op != Op::ConstBV)
        return nullptr;
    const ExprPtr& inner = ext->args[0];
    const uint32_t width = inner->sort.width;
    if (width >= ext->sort.width)
        return nullptr;

    const bool isSigned = extension == Op::SExt;
    const bool fits = isSigned ? upperBitsSignExtended(cst->bits(), width)
                               : upperBitsZero(cst->bits(), width);
    if (!fits) {
        // No zero-extended value equals a constant with higher bits set.
        if (!isSigned && (op == Op::Eq || op == Op::Ne))
            return makeBool(op == Op::Ne);
        return nullptr;
    }
    ExprPtr var = narrowBV(inner, Sort::bv(width, isSigned));
    ExprPtr narrowCst = interner_.makeBV(bvResize(cst->bits(), width, false), isSigned);
    if (swapped)
        std::swap(var, narrowCst);
    return interner_.make(op, Sort::boolean(), {std::move(var), std::move(narrowCst)});
}

} // namespace formalrnm::ir
