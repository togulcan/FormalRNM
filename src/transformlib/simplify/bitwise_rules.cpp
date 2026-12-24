// SPDX-License-Identifier: MIT
#include "const_eval.hpp"
#include "ir_simplify.hpp"

#include <algorithm>
#include <functional>
#include <utility>

namespace formalrnm::ir {

namespace {

template <typename BitOp>
std::vector<bool> zipBits(const std::vector<bool>& a, const std::vector<bool>& b, BitOp&& op) {
    std::vector<bool> out(a.size());
    for (size_t i = 0; i < out.size(); ++i)
        out[i] = op(a[i], b[i]);
    return out;
}

/// The shift count, saturated at `width`: larger counts all shift every bit out.
uint32_t saturatedShiftCount(const std::vector<bool>& count, uint32_t width) {
    if (!upperBitsZero(count, 32))
        return width;
    const uint64_t value = *bvToU64(bvResize(count, 32, false));
    return value < width ? static_cast<uint32_t>(value) : width;
}

} // namespace

ExprPtr IrSimplifier::simplifyBitNot(Sort sort, const ExprPtr& a) {
    if (a->op == Op::ConstBV)
        return interner_.makeBV(bvNot(a->bits()), sort.isSigned);
    if (a->op == Op::BitNot && a->args.size() == 1 && a->args[0]->sort == sort)
        return a->args[0];
    return interner_.make(Op::BitNot, sort, {a});
}

ExprPtr IrSimplifier::simplifyReduction(Op op, const ExprPtr& a) {
    if (a->op == Op::ConstBV) {
        const auto& bits = a->bits();
        switch (op) {
            case Op::RedAnd: return makeBool(bvIsAllOnes(bits));
            case Op::RedOr: return makeBool(!bvIsZero(bits));
            default: return makeBool(std::count(bits.begin(), bits.end(), true) % 2 != 0);
        }
    }
    if (a->sort == Sort::boolean())
        return a;
    return interner_.make(op, Sort::boolean(), {a});
}

ExprPtr IrSimplifier::simplifyBitAnd(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (areConstBV(l, r))
        return interner_.makeBV(zipBits(l->bits(), r->bits(), std::logical_and<>()),
                                sort.isSigned);
    if (isZeroBV(l) || isZeroBV(r))
        return makeZero(sort);
    if (isAllOnesBV(l))
        return r;
    if (isAllOnesBV(r) || l == r)
        return l;
    return interner_.make(Op::BitAnd, sort, {l, r});
}

ExprPtr IrSimplifier::simplifyBitOr(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (areConstBV(l, r))
        return interner_.makeBV(zipBits(l->bits(), r->bits(), std::logical_or<>()), sort.isSigned);
    if (isZeroBV(l))
        return r;
    if (isZeroBV(r) || isAllOnesBV(l))
        return l;
    if (isAllOnesBV(r))
        return r;
    if (l == r)
        return l;
    return interner_.make(Op::BitOr, sort, {l, r});
}

ExprPtr IrSimplifier::simplifyBitXor(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (areConstBV(l, r))
        return interner_.makeBV(zipBits(l->bits(), r->bits(), std::not_equal_to<>()),
                                sort.isSigned);
    if (isZeroBV(l))
        return r;
    if (isZeroBV(r))
        return l;
    if (l == r)
        return makeZero(sort);
    return interner_.make(Op::BitXor, sort, {l, r});
}

// IEEE 1800 §11.4.10: the shift count is an unsigned number of any width, and only `AShr` of a
// signed left operand fills with the sign bit.
ExprPtr IrSimplifier::simplifyShift(Op op, Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (isZeroBV(r))
        return l;
    if (!areConstBV(l, r))
        return interner_.make(op, sort, {l, r});

    const auto& bits = l->bits();
    const uint32_t width = l->sort.width;
    const uint32_t shift = saturatedShiftCount(r->bits(), width);
    const bool signFill = op == Op::AShr && l->sort.isSigned && !bits.empty() && bits.back();
    std::vector<bool> out(width, signFill);
    if (op == Op::Shl)
        std::copy(bits.begin(), bits.end() - shift, out.begin() + shift);
    else
        std::copy(bits.begin() + shift, bits.end(), out.begin());
    return interner_.makeBV(std::move(out), sort.isSigned);
}

} // namespace formalrnm::ir
