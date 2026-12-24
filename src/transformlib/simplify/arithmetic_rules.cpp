// SPDX-License-Identifier: MIT
#include "const_eval.hpp"
#include "ir_simplify.hpp"

#include <limits>
#include <string>

namespace formalrnm::ir {

namespace {

/// The exact text of `op(l, r)`, or nullopt unless both are constants and the result is exact.
template <typename RatOp>
std::optional<std::string> foldReal(const ExprPtr& l, const ExprPtr& r, RatOp&& op) {
    const auto a = constRat(l);
    const auto b = constRat(r);
    if (!a || !b)
        return std::nullopt;
    const auto result = op(*a, *b);
    if (!result)
        return std::nullopt;
    return formatSmallRat(*result);
}

/// Operands of a signed division whose quotient does not fit in 64 bits.
bool overflowsSignedDiv(int64_t num, int64_t den) {
    return den == -1 && num == std::numeric_limits<int64_t>::min();
}

} // namespace

ExprPtr IrSimplifier::simplifyNeg(Sort sort, const ExprPtr& a) {
    if (a->op == Op::ConstBV)
        return interner_.makeBV(bvNeg(a->bits()), sort.isSigned);
    if (const auto r = constRat(a)) {
        if (const auto negated = negSmallRat(*r))
            return interner_.makeReal(formatSmallRat(*negated));
    }
    if (a->op == Op::Neg && a->args.size() == 1 && a->args[0]->sort == sort)
        return a->args[0];
    return interner_.make(Op::Neg, sort, {a});
}

ExprPtr IrSimplifier::simplifyAdd(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (sort.isBV()) {
        if (areConstBV(l, r))
            return interner_.makeBV(bvAdd(l->bits(), r->bits()), sort.isSigned);
        if (isZeroBV(l))
            return r;
        if (isZeroBV(r))
            return l;
    } else {
        if (auto sum = foldReal(l, r, addSmallRat))
            return interner_.makeReal(std::move(*sum));
        if (isZeroReal(l))
            return r;
        if (isZeroReal(r))
            return l;
    }
    return interner_.make(Op::Add, sort, {l, r});
}

ExprPtr IrSimplifier::simplifySub(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (sort.isBV()) {
        if (areConstBV(l, r))
            return interner_.makeBV(bvSub(l->bits(), r->bits()), sort.isSigned);
        if (isZeroBV(r))
            return l;
    } else {
        if (auto difference = foldReal(l, r, subSmallRat))
            return interner_.makeReal(std::move(*difference));
        if (isZeroReal(r))
            return l;
    }
    if (l == r)
        return makeZero(sort);
    return interner_.make(Op::Sub, sort, {l, r});
}

ExprPtr IrSimplifier::simplifyMul(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (sort.isBV()) {
        if (areConstBV(l, r))
            return interner_.makeBV(bvMul(l->bits(), r->bits()), sort.isSigned);
        if (isZeroBV(l) || isZeroBV(r))
            return makeZero(sort);
        if (isOneBV(l))
            return r;
        if (isOneBV(r))
            return l;
    } else {
        if (auto product = foldReal(l, r, mulSmallRat))
            return interner_.makeReal(std::move(*product));
        if (isZeroReal(l) || isZeroReal(r))
            return makeZero(sort);
        if (isOneReal(l))
            return r;
        if (isOneReal(r))
            return l;
    }
    return interner_.make(Op::Mul, sort, {l, r});
}

// A division by zero is left alone: its result is unconstrained, which only the solver can express.
ExprPtr IrSimplifier::simplifyDiv(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (sort.isBV()) {
        if (isOneBV(r))
            return l;
        if (areConstBV(l, r) && sort.width <= 64 && !isZeroBV(r)) {
            const uint64_t ul = *bvToU64(l->bits());
            const uint64_t ur = *bvToU64(r->bits());
            if (!sort.isSigned)
                return interner_.makeBV(ul / ur, sort.width, false);
            const int64_t sl = signExtend64(ul, sort.width);
            const int64_t sr = signExtend64(ur, sort.width);
            if (!overflowsSignedDiv(sl, sr))
                return interner_.makeBV(static_cast<uint64_t>(sl / sr), sort.width, true);
        }
    } else {
        if (auto quotient = foldReal(l, r, divSmallRat))
            return interner_.makeReal(std::move(*quotient));
        if (isOneReal(r))
            return l;
    }
    return interner_.make(Op::Div, sort, {l, r});
}

ExprPtr IrSimplifier::simplifyMod(Sort sort, const ExprPtr& l, const ExprPtr& r) {
    if (sort.isBV() && areConstBV(l, r) && sort.width <= 64 && !isZeroBV(r)) {
        const uint64_t ul = *bvToU64(l->bits());
        const uint64_t ur = *bvToU64(r->bits());
        if (!sort.isSigned)
            return interner_.makeBV(ul % ur, sort.width, false);
        const int64_t sl = signExtend64(ul, sort.width);
        const int64_t sr = signExtend64(ur, sort.width);
        const int64_t rem = overflowsSignedDiv(sl, sr) ? 0 : sl % sr;
        return interner_.makeBV(static_cast<uint64_t>(rem), sort.width, true);
    }
    return interner_.make(Op::Mod, sort, {l, r});
}

ExprPtr IrSimplifier::simplifyIntToReal(const ExprPtr& a) {
    if (a->op == Op::ConstBV && a->sort.width <= 63) {
        auto u = bvToU64(a->bits());
        if (a->sort.isSigned) {
            int64_t sv = signExtend64(*u, a->sort.width);
            return interner_.makeReal(std::to_string(sv) + ".0");
        }
        return interner_.makeReal(std::to_string(*u) + ".0");
    }
    return interner_.make(Op::IntToReal, Sort::real(), {a});
}

} // namespace formalrnm::ir
