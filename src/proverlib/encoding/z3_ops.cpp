// SPDX-License-Identifier: MIT
#include "z3_ops.hpp"

#include "rational.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>

namespace formalrnm::prover {

using ir::Op;

namespace {

uint32_t widthOf(const z3::expr& e) { return e.get_sort().bv_size(); }

z3::expr zeroBV(const z3::expr& like) { return like.ctx().bv_val(0, widthOf(like)); }

bool isNonZeroConstBV(const ir::Expr& e) {
    return e.op == Op::ConstBV && std::ranges::any_of(e.bits(), [](bool bit) { return bit; });
}

bool isNonZeroConstReal(const ir::Expr& e) {
    if (e.op != Op::ConstReal || e.text().empty())
        return false;
    if (auto r = ir::parseSmallReal(e.text()))
        return r->num != 0;
    for (char c : e.text()) {
        if (c >= '1' && c <= '9')
            return true;
        if (c == 'e' || c == 'E' || c == '/')
            break;
    }
    return false;
}

/// Bits `lo + width - 1 : lo` of a constant, for a width of at most 64.
z3::expr constChunk(z3::context& ctx, const ir::Expr& e, uint32_t lo, uint32_t width) {
    const auto& bits = e.bits();
    uint64_t value = 0;
    for (uint32_t i = 0; i < width; ++i) {
        if (lo + i < bits.size() && bits[lo + i])
            value |= uint64_t{1} << i;
    }
    return ctx.bv_val(value, width);
}

z3::expr encodeConstBV(z3::context& ctx, const ir::Expr& e) {
    // Wide constants are a concatenation of 64-bit chunks, the most significant one first.
    uint32_t pos = e.sort.width;
    std::optional<z3::expr> acc;
    while (pos > 0) {
        const uint32_t width = pos % 64 != 0 ? pos % 64 : 64;
        pos -= width;
        const z3::expr chunk = constChunk(ctx, e, pos, width);
        acc = acc ? z3::concat(*acc, chunk) : chunk;
    }
    if (!acc)
        throw std::runtime_error("bit-vector constant without bits in SMT encoder");
    return *acc;
}

z3::expr reductionXor(const z3::expr& a) {
    z3::expr acc = a.extract(0, 0);
    for (uint32_t i = 1; i < widthOf(a); ++i)
        acc = acc ^ a.extract(i, i);
    return acc;
}

/// `quotient` unless `b` is zero, and then the arbitrary value `undefined`.
z3::expr unlessZero(const z3::expr& b, const z3::expr& zero, const z3::expr& undefined,
                    const z3::expr& quotient) {
    return z3::ite(b == zero, undefined, quotient);
}

z3::expr encodeDiv(const ir::Expr& e, const z3::expr& a, const z3::expr& b, AuxNames& aux) {
    z3::context& ctx = a.ctx();
    const ir::Expr& divisor = *e.args[1];
    if (e.sort.isReal()) {
        if (isNonZeroConstReal(divisor))
            return a / b;
        const z3::expr undefined = ctx.real_const(("__rdiv0_" + aux.next()).c_str());
        return unlessZero(b, ctx.real_val(0), undefined, a / b);
    }
    const z3::expr quotient = e.sort.isSigned ? (a / b) : z3::udiv(a, b);
    if (isNonZeroConstBV(divisor))
        return quotient;
    const z3::expr undefined = ctx.bv_const(("__div0_" + aux.next()).c_str(), widthOf(a));
    return unlessZero(b, zeroBV(a), undefined, quotient);
}

z3::expr encodeMod(const ir::Expr& e, const z3::expr& a, const z3::expr& b, AuxNames& aux) {
    const z3::expr remainder = e.sort.isSigned ? z3::srem(a, b) : z3::urem(a, b);
    if (isNonZeroConstBV(*e.args[1]))
        return remainder;
    const z3::expr undefined = a.ctx().bv_const(("__mod0_" + aux.next()).c_str(), widthOf(a));
    return unlessZero(b, zeroBV(a), undefined, remainder);
}

} // namespace

z3::expr toBool(const z3::expr& e) {
    if (e.is_bool())
        return e;
    if (e.is_bv())
        return e != zeroBV(e);
    if (e.is_real())
        return e != e.ctx().real_val(0);
    throw std::runtime_error("cannot convert Z3 expression to boolean");
}

z3::expr bv1FromBool(const z3::expr& b) {
    return z3::ite(b, b.ctx().bv_val(1, 1), b.ctx().bv_val(0, 1));
}

z3::expr resizeBV(const z3::expr& a, uint32_t targetWidth, bool isSigned) {
    const uint32_t width = widthOf(a);
    if (width == targetWidth)
        return a;
    if (targetWidth < width)
        return a.extract(targetWidth - 1, 0);
    return isSigned ? z3::sext(a, targetWidth - width) : z3::zext(a, targetWidth - width);
}

z3::expr encodeConst(z3::context& ctx, const ir::Expr& e) {
    return e.op == Op::ConstBV ? encodeConstBV(ctx, e) : ctx.real_val(e.text().c_str());
}

z3::expr encodeUnary(Op op, const z3::expr& a) {
    switch (op) {
        case Op::BitNot: return ~a;
        case Op::Neg: return -a;
        case Op::LogNot: return bv1FromBool(!toBool(a));
        case Op::RedAnd: return bv1FromBool(a == ~zeroBV(a));
        case Op::RedOr: return bv1FromBool(a != zeroBV(a));
        case Op::RedXor: return reductionXor(a);
        default: throw std::runtime_error("unexpected unary operator in SMT encoder");
    }
}

z3::expr encodeBitwise(Op op, const z3::expr& a, const z3::expr& b) {
    switch (op) {
        case Op::BitAnd: return a & b;
        case Op::BitOr: return a | b;
        case Op::BitXor: return a ^ b;
        default: throw std::runtime_error("unexpected bitwise operator in SMT encoder");
    }
}

z3::expr encodeShift(Op op, const z3::expr& a, const z3::expr& amount, bool signedOperand) {
    const uint32_t aw = widthOf(a);
    const uint32_t bw = widthOf(amount);
    // IEEE 1800 §11.4.10: `>>>` sign-fills ONLY when the left operand/result is signed;
    // unsigned `>>>` fills with zeros identically to `>>`.
    const bool signFill = op == Op::AShr && signedOperand;

    auto shiftBy = [&](const z3::expr& by) {
        if (op == Op::Shl)
            return z3::shl(a, by);
        return signFill ? z3::ashr(a, by) : z3::lshr(a, by);
    };

    // When shift-amount width <= operand width, zero-extending preserves its exact
    // unsigned value (IEEE 1800 shift RHS is always treated as unsigned).
    if (bw <= aw)
        return shiftBy(resizeBV(amount, aw, /*isSigned=*/false));

    // When shift-amount width > operand width, truncating directly would wrap large
    // shift counts (e.g. `8'hFF >> 32'd256` -> shift by 0). Any nonzero bit at or above
    // bit `aw` guarantees unsigned shift >= 2^aw > aw, so saturate to zero or sign-fill.
    const z3::expr high = amount.extract(bw - 1, aw);
    const z3::expr shifted = shiftBy(amount.extract(aw - 1, 0));
    const z3::expr zero = zeroBV(a);
    const z3::expr overflow =
        signFill ? z3::ite(a.extract(aw - 1, aw - 1) == a.ctx().bv_val(1, 1), ~zero, zero) : zero;
    return z3::ite(high != zeroBV(high), overflow, shifted);
}

z3::expr encodeCompare(Op op, const z3::expr& a, const z3::expr& b, bool isSigned) {
    const bool isUnsigned = a.is_bv() && !isSigned;
    switch (op) {
        case Op::Eq: return bv1FromBool(a == b);
        case Op::Ne: return bv1FromBool(a != b);
        case Op::Lt: return bv1FromBool(isUnsigned ? z3::ult(a, b) : a < b);
        case Op::Le: return bv1FromBool(isUnsigned ? z3::ule(a, b) : a <= b);
        case Op::Gt: return bv1FromBool(isUnsigned ? z3::ugt(a, b) : a > b);
        case Op::Ge: return bv1FromBool(isUnsigned ? z3::uge(a, b) : a >= b);
        default: throw std::runtime_error("unexpected comparison in SMT encoder");
    }
}

z3::expr encodeArith(const ir::Expr& e, const z3::expr& a, const z3::expr& b, AuxNames& aux) {
    switch (e.op) {
        case Op::Add: return a + b;
        case Op::Sub: return a - b;
        case Op::Mul: return a * b;
        case Op::Div: return encodeDiv(e, a, b, aux);
        case Op::Mod: return encodeMod(e, a, b, aux);
        default: throw std::runtime_error("unexpected arithmetic operator in SMT encoder");
    }
}

} // namespace formalrnm::prover
