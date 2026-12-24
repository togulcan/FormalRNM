// SPDX-License-Identifier: MIT
#include "const_eval.hpp"

#include "bit_ops.hpp"

#include <bit>
#include <limits>
#include <unordered_map>

namespace formalrnm::frontend {

namespace {

using Bits = std::optional<uint64_t>;

uint64_t maskWidth(uint64_t v, uint32_t width) {
    return width >= 64 ? v : v & ((uint64_t{1} << width) - 1);
}

Bits divide(const ir::Expr& e, uint64_t l, uint64_t r) {
    const bool wantQuotient = e.op == ir::Op::Div;
    if (r == 0)
        return std::nullopt;
    if (!e.sort.isSigned)
        return wantQuotient ? l / r : l % r;
    const int64_t sl = ir::signExtend64(l, e.args[0]->sort.width);
    const int64_t sr = ir::signExtend64(r, e.args[1]->sort.width);
    if (sr == -1 && sl == std::numeric_limits<int64_t>::min()) // overflows in C++
        return wantQuotient ? static_cast<uint64_t>(sl) : 0;
    return static_cast<uint64_t>(wantQuotient ? sl / sr : sl % sr);
}

bool compare(const ir::Expr& e, uint64_t l, uint64_t r) {
    auto holds = [&](auto a, auto b) {
        switch (e.op) {
            case ir::Op::Lt: return a < b;
            case ir::Op::Le: return a <= b;
            case ir::Op::Gt: return a > b;
            default: return a >= b;
        }
    };
    if (e.args[0]->sort.isSigned && e.args[1]->sort.isSigned) {
        return holds(ir::signExtend64(l, e.args[0]->sort.width),
                     ir::signExtend64(r, e.args[1]->sort.width));
    }
    return holds(l, r);
}

Bits shiftRight(const ir::Expr& e, uint64_t l, uint64_t r) {
    const uint32_t w = e.sort.width;
    if (e.op == ir::Op::LShr || !e.args[0]->sort.isSigned)
        return r >= w ? 0 : l >> r;
    const int64_t sl = ir::signExtend64(l, e.args[0]->sort.width);
    if (r >= w)
        return sl < 0 ? ~uint64_t{0} : uint64_t{0};
    return static_cast<uint64_t>(sl >> r);
}

/// Evaluates every shared subexpression once. Loop unrolling produces expressions whose size as a
/// tree is exponential in the number of iterations (`x = x + x`).
class ConstEvaluator {
public:
    Bits eval(const ir::ExprPtr& e) {
        if (!e || !e->sort.isBV() || e->sort.width > 64)
            return std::nullopt;
        if (e->args.empty())
            return e->op == ir::Op::ConstBV ? ir::bvToU64(e->bits()) : std::nullopt;
        if (const auto it = memo_.find(e.get()); it != memo_.end())
            return it->second;
        Bits v = compute(*e);
        if (v)
            v = maskWidth(*v, e->sort.width);
        memo_.emplace(e.get(), v);
        return v;
    }

private:
    Bits compute(const ir::Expr& e) {
        if (e.op == ir::Op::Concat)
            return concat(e);
        const Bits a = eval(e.args[0]);
        switch (e.op) {
            case ir::Op::Ite: return a ? eval(*a != 0 ? e.args[1] : e.args[2]) : std::nullopt;
            case ir::Op::LogAnd:
                if (a && *a == 0)
                    return 0;
                break;
            case ir::Op::LogOr:
                if (a && *a != 0)
                    return 1;
                break;
            default: break;
        }
        if (!a)
            return std::nullopt;
        if (e.args.size() == 1)
            return unary(e, *a);
        const Bits b = e.args.size() == 2 ? eval(e.args[1]) : std::nullopt;
        return b ? binary(e, *a, *b) : std::nullopt;
    }

    static Bits unary(const ir::Expr& e, uint64_t a) {
        const uint32_t argWidth = e.args[0]->sort.width;
        switch (e.op) {
            case ir::Op::BitNot: return ~a;
            case ir::Op::Neg: return uint64_t{0} - a;
            case ir::Op::LogNot: return a == 0;
            case ir::Op::RedAnd: return a == maskWidth(~uint64_t{0}, argWidth);
            case ir::Op::RedOr: return a != 0;
            case ir::Op::RedXor: return std::popcount(a) & 1u;
            case ir::Op::ZExt: return a;
            case ir::Op::SExt: return static_cast<uint64_t>(ir::signExtend64(a, argWidth));
            case ir::Op::Extract: return a >> e.lo(); // `lo` is below the argument's width
            default: return std::nullopt;
        }
    }

    static Bits binary(const ir::Expr& e, uint64_t l, uint64_t r) {
        switch (e.op) {
            case ir::Op::Add: return l + r;
            case ir::Op::Sub: return l - r;
            case ir::Op::Mul: return l * r;
            case ir::Op::Div:
            case ir::Op::Mod: return divide(e, l, r);
            case ir::Op::BitAnd: return l & r;
            case ir::Op::BitOr: return l | r;
            case ir::Op::BitXor: return l ^ r;
            case ir::Op::Shl: return r >= e.sort.width ? 0 : l << r;
            case ir::Op::LShr:
            case ir::Op::AShr: return shiftRight(e, l, r);
            case ir::Op::Eq: return l == r;
            case ir::Op::Ne: return l != r;
            case ir::Op::Lt:
            case ir::Op::Le:
            case ir::Op::Gt:
            case ir::Op::Ge: return compare(e, l, r);
            case ir::Op::LogAnd: return l != 0 && r != 0;
            case ir::Op::LogOr: return l != 0 || r != 0;
            default: return std::nullopt;
        }
    }

    Bits concat(const ir::Expr& e) {
        uint64_t res = 0;
        for (const auto& part : e.args) {
            const Bits v = eval(part);
            if (!v)
                return std::nullopt;
            res = part->sort.width >= 64 ? *v : (res << part->sort.width) | *v;
        }
        return res;
    }

    std::unordered_map<const ir::Expr*, Bits> memo_;
};

} // namespace

std::optional<uint64_t> evalConstBits(const ir::ExprPtr& e) { return ConstEvaluator{}.eval(e); }

std::optional<int64_t> evalConstInt(const ir::ExprPtr& e) {
    const auto bits = evalConstBits(e);
    if (!bits)
        return std::nullopt;
    return e->sort.isSigned ? ir::signExtend64(*bits, e->sort.width) : static_cast<int64_t>(*bits);
}

} // namespace formalrnm::frontend
