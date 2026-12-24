// SPDX-License-Identifier: MIT
#include "float_evaluator.hpp"

#include "bit_ops.hpp"
#include "rational.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace formalrnm::replay {

using ir::Op;
using Bits = std::vector<bool>;

namespace {

constexpr uint32_t kMantissaBits = std::numeric_limits<double>::digits;

Value boolean(bool b) { return Bits{b}; }

template <typename T>
Value compare(Op op, const T& l, const T& r) {
    switch (op) {
        case Op::Eq: return boolean(l == r);
        case Op::Ne: return boolean(l != r);
        case Op::Lt: return boolean(l < r);
        case Op::Le: return boolean(l <= r);
        case Op::Gt: return boolean(l > r);
        case Op::Ge: return boolean(l >= r);
        default: return {};
    }
}

/// The low `width` bits of an integral `x` in two's complement.
Value integerBits(double x, uint32_t width) {
    if (!std::isfinite(x))
        return {};
    int exponent = 0;
    const double fraction = std::frexp(std::abs(x), &exponent); // in [0.5, 1), or 0
    auto mantissa = static_cast<uint64_t>(std::ldexp(fraction, kMantissaBits));
    int64_t shift = int64_t{exponent} - kMantissaBits;
    if (shift < 0) { // drops only zeros, since `x` is integral
        mantissa = shift > -64 ? mantissa >> -shift : 0;
        shift = 0;
    }
    Bits bits(width, false);
    for (uint32_t i = 0; i < kMantissaBits && shift + i < width; ++i)
        bits[static_cast<size_t>(shift) + i] = ((mantissa >> i) & 1u) != 0;
    return x < 0 ? ir::bvNeg(bits) : bits;
}

/// The double nearest to an integer of any width.
double integerToDouble(const Bits& bits, bool isSigned) {
    if (const auto v = ir::bvToU64(bits)) {
        return isSigned ? static_cast<double>(
                              ir::signExtend64(*v, static_cast<uint32_t>(bits.size())))
                        : static_cast<double>(*v);
    }
    const bool negative = isSigned && bits.back();
    const Bits magnitude = negative ? ir::bvNeg(bits) : bits;
    size_t top = magnitude.size();
    while (top > 64 && !magnitude[top - 1])
        --top;
    // The leading 64 bits, the last of which also stands for all bits below them. The conversion
    // then rounds in the same direction as for the whole number.
    const size_t low = top - 64;
    uint64_t leading = 0;
    for (size_t i = 0; i < 64; ++i)
        leading |= uint64_t{magnitude[low + i]} << i;
    if (std::find(magnitude.begin(), magnitude.begin() + static_cast<std::ptrdiff_t>(low), true) !=
        magnitude.begin() + static_cast<std::ptrdiff_t>(low))
        leading |= 1;
    const double value = std::ldexp(static_cast<double>(leading), static_cast<int>(low));
    return negative ? -value : value;
}

Value divide(const ir::Expr& e, const Bits& l, const Bits& r) {
    const auto num = ir::bvToU64(l);
    const auto den = ir::bvToU64(r);
    if (!num || !den || *den == 0)
        return {};
    const bool quotient = e.op == Op::Div;
    const uint32_t width = e.sort.width;
    if (!e.sort.isSigned)
        return ir::u64ToBV(quotient ? *num / *den : *num % *den, width);
    const int64_t sNum = ir::signExtend64(*num, width);
    const int64_t sDen = ir::signExtend64(*den, width);
    if (sDen == -1) // the most negative number overflows in C++
        return quotient ? ir::bvNeg(l) : Bits(width, false);
    return ir::u64ToBV(static_cast<uint64_t>(quotient ? sNum / sDen : sNum % sDen), width);
}

Bits shift(const ir::Expr& e, const Bits& l, const Bits& amount) {
    const auto width = static_cast<uint32_t>(l.size());
    const bool fill = e.op == Op::AShr && e.args[0]->sort.isSigned && l.back();
    Bits out(width, fill);
    if (!ir::upperBitsZero(amount, 32))
        return out;
    const uint64_t by = *ir::bvToU64(ir::bvResize(amount, 32, /*signExt=*/false));
    for (uint64_t i = by; i < width; ++i) {
        if (e.op == Op::Shl)
            out[i] = l[i - by];
        else
            out[i - by] = l[i];
    }
    return out;
}

Bits bitwise(Op op, const Bits& l, const Bits& r) {
    Bits out(l.size());
    for (size_t i = 0; i < out.size(); ++i) {
        switch (op) {
            case Op::BitAnd: out[i] = l[i] && r[i]; break;
            case Op::BitOr: out[i] = l[i] || r[i]; break;
            default: out[i] = l[i] != r[i]; break;
        }
    }
    return out;
}

Value unary(const ir::Expr& e, const Bits& a) {
    switch (e.op) {
        case Op::BitNot: return ir::bvNot(a);
        case Op::Neg: return ir::bvNeg(a);
        case Op::LogNot: return boolean(ir::bvIsZero(a));
        case Op::RedAnd: return boolean(ir::bvIsAllOnes(a));
        case Op::RedOr: return boolean(!ir::bvIsZero(a));
        case Op::RedXor: return boolean(std::count(a.begin(), a.end(), true) % 2 != 0);
        case Op::Extract:
            return Bits(a.begin() + static_cast<std::ptrdiff_t>(e.lo()),
                        a.begin() + static_cast<std::ptrdiff_t>(e.hi()) + 1);
        case Op::ZExt: return ir::bvResize(a, e.sort.width, /*signExt=*/false);
        case Op::SExt: return ir::bvResize(a, e.sort.width, /*signExt=*/true);
        case Op::IntToReal: return integerToDouble(a, e.args[0]->sort.isSigned);
        default: return {};
    }
}

Value unary(const ir::Expr& e, double a) {
    switch (e.op) {
        case Op::Neg: return -a;
        case Op::RealToIntRound: return integerBits(std::round(a), e.sort.width);
        case Op::RealToIntTrunc: return integerBits(std::trunc(a), e.sort.width);
        default: return {};
    }
}

Value binary(const ir::Expr& e, const Bits& l, const Bits& r) {
    switch (e.op) {
        case Op::Add: return ir::bvAdd(l, r);
        case Op::Sub: return ir::bvSub(l, r);
        case Op::Mul: return ir::bvMul(l, r);
        case Op::Div:
        case Op::Mod: return divide(e, l, r);
        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor: return bitwise(e.op, l, r);
        case Op::Shl:
        case Op::LShr:
        case Op::AShr: return shift(e, l, r);
        default:
            return compare(e.op,
                           e.args[0]->sort.isSigned ? ir::bvCmpSigned(l, r)
                                                    : ir::bvCmpUnsigned(l, r),
                           0);
    }
}

Value binary(const ir::Expr& e, double l, double r) {
    switch (e.op) {
        case Op::Add: return l + r;
        case Op::Sub: return l - r;
        case Op::Mul: return l * r;
        case Op::Div: return l / r;
        default: return compare(e.op, l, r);
    }
}

} // namespace

std::optional<bool> truth(const Value& v) {
    if (const auto* bits = std::get_if<Bits>(&v))
        return !ir::bvIsZero(*bits);
    if (const auto* real = std::get_if<double>(&v))
        return *real != 0.0;
    return std::nullopt;
}

const Value& FloatEvaluator::eval(const ir::ExprPtr& e) {
    if (e->op == Op::Var)
        return signals_[e->var()];
    // References into the map stay valid while the operands add entries of their own.
    if (const auto it = memo_.find(e.get()); it != memo_.end())
        return it->second;
    Value v = compute(*e);
    return memo_.emplace(e.get(), std::move(v)).first->second;
}

Value FloatEvaluator::compute(const ir::Expr& e) {
    switch (e.op) {
        case Op::ConstBV: return e.bits();
        case Op::ConstReal: {
            const auto value = ir::parseDouble(e.text());
            return value ? Value(*value) : Value();
        }
        case Op::LogAnd:
        case Op::LogOr:
        case Op::Ite: return logic(e);
        case Op::Concat: return concat(e);
        default: break;
    }
    const Value& a = eval(e.args[0]);
    if (e.args.size() == 1) {
        if (const auto* bits = std::get_if<Bits>(&a))
            return unary(e, *bits);
        if (const auto* real = std::get_if<double>(&a))
            return unary(e, *real);
        return {};
    }
    const Value& b = eval(e.args[1]);
    if (const auto *l = std::get_if<Bits>(&a), *r = std::get_if<Bits>(&b); l && r)
        return binary(e, *l, *r);
    if (const auto *l = std::get_if<double>(&a), *r = std::get_if<double>(&b); l && r)
        return binary(e, *l, *r);
    return {};
}

Value FloatEvaluator::logic(const ir::Expr& e) {
    const auto a = truth(eval(e.args[0]));
    if (e.op == Op::Ite)
        return a ? eval(e.args[*a ? 1 : 2]) : Value();
    const bool decisive = e.op == Op::LogOr; // the operand that settles the result alone
    if (a == decisive)
        return boolean(decisive);
    const auto b = truth(eval(e.args[1]));
    if (b == decisive)
        return boolean(decisive);
    return a && b ? boolean(!decisive) : Value();
}

Value FloatEvaluator::concat(const ir::Expr& e) {
    Bits out;
    out.reserve(e.sort.width);
    for (size_t i = e.args.size(); i-- > 0;) { // operands are MSB first
        const auto* part = std::get_if<Bits>(&eval(e.args[i]));
        if (!part)
            return {};
        out.insert(out.end(), part->begin(), part->end());
    }
    return out;
}

} // namespace formalrnm::replay
