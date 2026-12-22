// SPDX-License-Identifier: MIT
#include "z3_encoder.hpp"

#include "ir_simplify.hpp"

#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace formalrnm::prover {

Z3TsEncoder::Z3TsEncoder(const ir::TransitionSystem& ts, z3::context& ctx, std::string symPrefix) :
    ts_(ts), ctx_(ctx), symPrefix_(std::move(symPrefix)) {}

void Z3TsEncoder::ensureCycle(uint32_t t) {
    while (cycleVars_.size() <= t) {
        const uint32_t cur = static_cast<uint32_t>(cycleVars_.size());
        std::vector<z3::expr> vars;
        vars.reserve(ts_.signals.size());
        for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
            const auto& sig = ts_.signals[id];
            std::string symName = symPrefix_ + std::to_string(id) + "@" + std::to_string(cur);
            if (sig.sort.isReal())
                vars.push_back(ctx_.real_const(symName.c_str()));
            else
                vars.push_back(ctx_.bv_const(symName.c_str(), sig.sort.width));
        }
        cycleVars_.push_back(std::move(vars));
        cycleMemo_.emplace_back();
        cycleBridgeMemo_.emplace_back();
    }
}

z3::expr Z3TsEncoder::sigVar(uint32_t t, ir::SignalId id) {
    ensureCycle(t);
    return cycleVars_[t][id];
}

void Z3TsEncoder::assertCycleConstraints(z3::solver& solver, uint32_t t, bool constrainInit,
                                         bool includeAssumes) {
    ensureCycle(t);
    if (t > 0)
        ensureCycle(t - 1);

    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        const auto& sig = ts_.signals[id];
        z3::expr curVar = sigVar(t, id);

        if (sig.kind == ir::SignalKind::Wire) {
            if (sig.def)
                solver.add(curVar == encodeExpr(t, sig.def));
        } else if (sig.kind == ir::SignalKind::State) {
            if (t == 0) {
                if (constrainInit && sig.init)
                    solver.add(curVar == encodeExpr(0, sig.init));
            } else {
                if (sig.next)
                    solver.add(curVar == encodeExpr(t - 1, sig.next));
                else
                    solver.add(curVar == sigVar(t - 1, id));
            }
        }
    }

    if (includeAssumes) {
        for (const auto* prop : ts_.assumes()) {
            z3::expr en = prop->enable ? toBool(encodeExpr(t, prop->enable)) : ctx_.bool_val(true);
            z3::expr cond = toBool(encodeExpr(t, prop->cond));
            solver.add(z3::implies(en, cond));
        }
    }

    flushAux(solver);
}

void Z3TsEncoder::flushAux(z3::solver& solver) {
    for (const auto& c : pendingAux_)
        solver.add(c);
    pendingAux_.clear();
}

z3::expr Z3TsEncoder::encodePropertyHolds(uint32_t t, const ir::Property& prop) {
    z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
    z3::expr cond = toBool(encodeExpr(t, prop.cond));
    return z3::implies(en, cond);
}

z3::expr Z3TsEncoder::encodePropertyViolation(uint32_t t, const ir::Property& prop) {
    z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
    z3::expr cond = toBool(encodeExpr(t, prop.cond));
    return en && !cond;
}

z3::expr Z3TsEncoder::encodeCoverHit(uint32_t t, const ir::Property& prop) {
    z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
    z3::expr cond = toBool(encodeExpr(t, prop.cond));
    if (prop.antecedent)
        return en && toBool(encodeExpr(t, prop.antecedent)) && cond;
    return en && cond;
}

z3::expr Z3TsEncoder::encodePropertyTrigger(uint32_t t, const ir::Property& prop) {
    z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
    if (prop.antecedent)
        return en && toBool(encodeExpr(t, prop.antecedent));
    return en;
}

z3::expr Z3TsEncoder::toBool(const z3::expr& e) {
    if (e.is_bool())
        return e;
    if (e.is_bv())
        return e != ctx_.bv_val(0, e.get_sort().bv_size());
    if (e.is_real())
        return e != ctx_.real_val(0);
    throw std::runtime_error("cannot convert Z3 expression to boolean");
}

z3::expr Z3TsEncoder::bv1FromBool(const z3::expr& b) {
    return z3::ite(b, ctx_.bv_val(1, 1), ctx_.bv_val(0, 1));
}

namespace {

std::string pow2DecimalString(uint32_t width) {
    // Base-10^9 big-integer doubling: ~9x fewer steps than per-digit decimal doubling.
    constexpr uint32_t kBase = 1'000'000'000u;
    std::vector<uint32_t> limbs{1u};
    uint32_t rem = width;
    while (rem > 0) {
        uint32_t shift = rem >= 30 ? 30u : rem;
        uint64_t carry = 0;
        for (uint32_t& limb : limbs) {
            uint64_t val = (static_cast<uint64_t>(limb) << shift) + carry;
            limb = static_cast<uint32_t>(val % kBase);
            carry = val / kBase;
        }
        while (carry > 0) {
            limbs.push_back(static_cast<uint32_t>(carry % kBase));
            carry /= kBase;
        }
        rem -= shift;
    }
    std::string out = std::to_string(limbs.back());
    for (size_t i = limbs.size() - 1; i-- > 0;) {
        std::string chunk = std::to_string(limbs[i]);
        out.append(9 - chunk.size(), '0');
        out.append(chunk);
    }
    return out;
}

z3::expr pow2IntVal(z3::context& ctx, uint32_t width) {
    if (width < 63)
        return ctx.int_val(static_cast<int64_t>(uint64_t{1} << width));
    return ctx.int_val(pow2DecimalString(width).c_str());
}

} // namespace

z3::expr Z3TsEncoder::linearIntToBV(const z3::expr& k, uint32_t width) {
    std::string idx = symPrefix_ + "_" + std::to_string(auxCounter_++);
    z3::expr res = ctx_.bv_const(("__r2i_bv_" + idx).c_str(), width);
    z3::expr q = ctx_.int_const(("__r2i_q_" + idx).c_str());

    z3::expr modulus = pow2IntVal(ctx_, width);
    z3::expr u = z3::bv2int(res, /*is_signed=*/false);
    pendingAux_.push_back(k == q * modulus + u);
    return res;
}

z3::expr Z3TsEncoder::resizeBV(const z3::expr& a, uint32_t targetWidth, bool isSigned) {
    uint32_t srcWidth = a.get_sort().bv_size();
    if (srcWidth == targetWidth)
        return a;
    if (targetWidth < srcWidth)
        return a.extract(targetWidth - 1, 0);
    uint32_t diff = targetWidth - srcWidth;
    return isSigned ? z3::sext(a, diff) : z3::zext(a, diff);
}

z3::expr Z3TsEncoder::encodeExpr(uint32_t t, const ir::ExprPtr& e) {
    if (!e)
        throw std::runtime_error("null IR expression encountered during SMT encoding");

    ensureCycle(t);
    auto& memo = cycleMemo_[t];
    if (auto it = memo.find(e.get()); it != memo.end())
        return it->second;

    z3::expr res = encodeExprUncached(t, e);
    memo.emplace(e.get(), res);
    return res;
}

z3::expr Z3TsEncoder::encodeConst(const ir::ExprPtr& e) {
    if (e->op == ir::Op::ConstBV) {
        const uint32_t w = e->sort.width;
        const auto& b = e->bits();
        auto packChunk = [&](uint32_t lo, uint32_t chunkW) {
            uint64_t v = 0;
            for (uint32_t i = 0; i < chunkW; ++i) {
                uint32_t idx = lo + i;
                if (idx < b.size() && b[idx])
                    v |= (uint64_t{1} << i);
            }
            return ctx_.bv_val(v, chunkW);
        };
        if (w <= 64)
            return packChunk(0, w);

        // Build wide bit-vectors (>64 bits) by concatenating 64-bit chunks MSB-first
        // with zero heap allocations.
        uint32_t rem = w % 64;
        uint32_t pos = w;
        std::optional<z3::expr> acc;
        if (rem > 0) {
            pos -= rem;
            acc = packChunk(pos, rem);
        }
        while (pos >= 64) {
            pos -= 64;
            z3::expr chunk = packChunk(pos, 64);
            acc = acc ? z3::concat(*acc, chunk) : chunk;
        }
        return *acc;
    }
    return ctx_.real_val(e->text().c_str());
}

z3::expr Z3TsEncoder::encodeUnary(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    z3::expr a = encodeExpr(t, e->args[0]);
    switch (e->op) {
        case Op::BitNot: return ~a;
        case Op::Neg: return -a;
        case Op::LogNot: return bv1FromBool(!toBool(a));
        case Op::RedAnd:
            return bv1FromBool(a == ~ctx_.bv_val(0, a.get_sort().bv_size()));
        case Op::RedOr:
            return bv1FromBool(a != ctx_.bv_val(0, a.get_sort().bv_size()));
        case Op::RedXor: {
            uint32_t w = a.get_sort().bv_size();
            z3::expr acc = a.extract(0, 0);
            for (uint32_t i = 1; i < w; ++i)
                acc = acc ^ a.extract(i, i);
            return acc;
        }
        default:
            throw std::runtime_error("unexpected unary operator in SMT encoder");
    }
}

namespace {

bool isNonZeroConstBV(const ir::ExprPtr& e) {
    if (!e || e->op != ir::Op::ConstBV)
        return false;
    for (bool bit : e->bits()) {
        if (bit)
            return true;
    }
    return false;
}

bool isNonZeroConstReal(const ir::ExprPtr& e) {
    if (!e || e->op != ir::Op::ConstReal || e->text().empty())
        return false;
    if (auto r = ir::parseSmallReal(e->text()))
        return r->num != 0;
    for (char c : e->text()) {
        if (c >= '1' && c <= '9')
            return true;
        if (c == 'e' || c == 'E' || c == '/')
            break;
    }
    return false;
}

} // namespace

z3::expr Z3TsEncoder::encodeBinaryArith(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    z3::expr a = encodeExpr(t, e->args[0]);
    z3::expr b = encodeExpr(t, e->args[1]);
    switch (e->op) {
        case Op::Add: return a + b;
        case Op::Sub: return a - b;
        case Op::Mul: return a * b;
        case Op::Div: {
            if (e->sort.isReal()) {
                if (isNonZeroConstReal(e->args[1]))
                    return a / b;
                z3::expr undef = ctx_.real_const(
                    ("__rdiv0_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str());
                return z3::ite(b == ctx_.real_val(0), undef, a / b);
            }
            z3::expr divRes = e->sort.isSigned ? (a / b) : z3::udiv(a, b);
            if (isNonZeroConstBV(e->args[1]))
                return divRes;
            uint32_t w = a.get_sort().bv_size();
            z3::expr undef = ctx_.bv_const(
                ("__div0_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str(), w);
            return z3::ite(b == ctx_.bv_val(0, w), undef, divRes);
        }
        case Op::Mod: {
            z3::expr remRes = e->sort.isSigned ? z3::srem(a, b) : z3::urem(a, b);
            if (isNonZeroConstBV(e->args[1]))
                return remRes;
            uint32_t w = a.get_sort().bv_size();
            z3::expr undef = ctx_.bv_const(
                ("__mod0_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str(), w);
            return z3::ite(b == ctx_.bv_val(0, w), undef, remRes);
        }
        default:
            throw std::runtime_error("unexpected arithmetic operator in SMT encoder");
    }
}

z3::expr Z3TsEncoder::encodeBitwiseAndShift(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    z3::expr a = encodeExpr(t, e->args[0]);
    z3::expr b = encodeExpr(t, e->args[1]);
    switch (e->op) {
        case Op::BitAnd: return a & b;
        case Op::BitOr: return a | b;
        case Op::BitXor: return a ^ b;
        case Op::Shl:
        case Op::LShr:
        case Op::AShr: {
            const uint32_t aw = a.get_sort().bv_size();
            const uint32_t bw = b.get_sort().bv_size();
            // IEEE 1800 §11.4.10: `>>>` sign-fills ONLY when the left operand/result is signed;
            // unsigned `>>>` fills with zeros identically to `>>`.
            const bool isSignedArithRight =
                (e->op == Op::AShr) && e->args[0]->sort.isSigned;

            auto applyShift = [&](const z3::expr& shAmt) -> z3::expr {
                if (e->op == Op::Shl)
                    return z3::shl(a, shAmt);
                if (isSignedArithRight)
                    return z3::ashr(a, shAmt);
                return z3::lshr(a, shAmt);
            };

            // When shift-amount width <= operand width, zero-extending preserves its exact
            // unsigned value (IEEE 1800 shift RHS is always treated as unsigned).
            if (bw <= aw)
                return applyShift(resizeBV(b, aw, /*isSigned=*/false));

            // When shift-amount width > operand width, truncating directly would wrap large
            // shift counts (e.g. `8'hFF >> 32'd256` -> shift by 0). Any nonzero bit at or above
            // bit `aw` guarantees unsigned shift >= 2^aw > aw, so saturate to zero or sign-fill.
            z3::expr hiBits = b.extract(bw - 1, aw);
            z3::expr loBits = b.extract(aw - 1, 0);
            z3::expr shifted = applyShift(loBits);
            z3::expr zero = ctx_.bv_val(0, aw);
            z3::expr overflowVal =
                isSignedArithRight
                    ? z3::ite(a.extract(aw - 1, aw - 1) == ctx_.bv_val(1, 1), ~zero, zero)
                    : zero;
            return z3::ite(hiBits != ctx_.bv_val(0, bw - aw), overflowVal, shifted);
        }
        default:
            throw std::runtime_error("unexpected bitwise/shift operator in SMT encoder");
    }
}

z3::expr Z3TsEncoder::encodeCompare(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    z3::expr a = encodeExpr(t, e->args[0]);
    z3::expr b = encodeExpr(t, e->args[1]);
    if (e->op == Op::Eq)
        return bv1FromBool(a == b);
    if (e->op == Op::Ne)
        return bv1FromBool(a != b);

    const bool useSignedOrReal = e->args[0]->sort.isReal() || e->args[0]->sort.isSigned;
    if (useSignedOrReal) {
        if (e->op == Op::Lt) return bv1FromBool(a < b);
        if (e->op == Op::Le) return bv1FromBool(a <= b);
        if (e->op == Op::Gt) return bv1FromBool(a > b);
        return bv1FromBool(a >= b);
    }
    if (e->op == Op::Lt) return bv1FromBool(z3::ult(a, b));
    if (e->op == Op::Le) return bv1FromBool(z3::ule(a, b));
    if (e->op == Op::Gt) return bv1FromBool(z3::ugt(a, b));
    return bv1FromBool(z3::uge(a, b));
}

z3::expr Z3TsEncoder::encodeDomainBridge(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    if (e->op == Op::IntToReal) {
        z3::expr a = encodeExpr(t, e->args[0]);
        z3::expr u = z3::bv2int(a, /*is_signed=*/false);
        if (e->args[0]->sort.isSigned) {
            // Express signed bv2int in terms of unsigned bv2int so Z3's E-graph shares
            // the same ubv_to_int term with linearIntToBV on round-trip conversions.
            uint32_t w = e->args[0]->sort.width;
            z3::expr mod = pow2IntVal(ctx_, w);
            z3::expr half = pow2IntVal(ctx_, w - 1);
            return z3::to_real(z3::ite(u >= half, u - mod, u));
        }
        return z3::to_real(u);
    }

    z3::expr r = encodeExpr(t, e->args[0]);
    BridgeKey key{e->op, r.id()};
    auto& bmap = cycleBridgeMemo_[t];
    auto it = bmap.find(key);
    if (it == bmap.end()) {
        z3::expr k = ctx_.int_const(
            ("__r2i_k_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str());
        z3::expr kr = z3::to_real(k);
        z3::expr zero = ctx_.real_val(0);

        if (e->op == Op::RealToIntTrunc) {
            z3::expr one = ctx_.real_val(1);
            pendingAux_.push_back(z3::implies(r >= zero, kr <= r && r < kr + one));
            pendingAux_.push_back(z3::implies(r < zero, kr - one < r && r <= kr));
        } else {
            z3::expr half = ctx_.real_val("1/2");
            pendingAux_.push_back(z3::implies(r >= zero, kr - half <= r && r < kr + half));
            pendingAux_.push_back(z3::implies(r < zero, kr - half < r && r <= kr + half));
        }
        z3::expr res = linearIntToBV(k, e->sort.width);
        bmap.emplace(key, CachedBridge{std::move(k), e->sort.width, res});
        return res;
    }

    // Reuse the exact same mathematical integer `k`, and if a wider BV encoding
    // already exists for `(t, op, arg)`, slice its low bits directly without
    // creating another `bv2int` constraint: `(k mod 2^W) mod 2^w == k mod 2^w`.
    if (it->second.widestBv && it->second.widestWidth >= e->sort.width) {
        if (it->second.widestWidth == e->sort.width)
            return *it->second.widestBv;
        return it->second.widestBv->extract(e->sort.width - 1, 0);
    }
    z3::expr res = linearIntToBV(it->second.kInt, e->sort.width);
    it->second.widestWidth = e->sort.width;
    it->second.widestBv = res;
    return res;
}

z3::expr Z3TsEncoder::encodeExprUncached(uint32_t t, const ir::ExprPtr& e) {
    using ir::Op;
    switch (e->op) {
        case Op::ConstBV:
        case Op::ConstReal:
            return encodeConst(e);

        case Op::Var:
            return sigVar(t, e->var());

        case Op::BitNot:
        case Op::Neg:
        case Op::LogNot:
        case Op::RedAnd:
        case Op::RedOr:
        case Op::RedXor:
            return encodeUnary(t, e);

        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::Div:
        case Op::Mod:
            return encodeBinaryArith(t, e);

        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor:
        case Op::Shl:
        case Op::LShr:
        case Op::AShr:
            return encodeBitwiseAndShift(t, e);

        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge:
            return encodeCompare(t, e);

        case Op::LogAnd:
            return bv1FromBool(toBool(encodeExpr(t, e->args[0])) &&
                               toBool(encodeExpr(t, e->args[1])));

        case Op::LogOr:
            return bv1FromBool(toBool(encodeExpr(t, e->args[0])) ||
                               toBool(encodeExpr(t, e->args[1])));

        case Op::Ite:
            return z3::ite(toBool(encodeExpr(t, e->args[0])), encodeExpr(t, e->args[1]),
                           encodeExpr(t, e->args[2]));

        case Op::Concat: {
            z3::expr acc = encodeExpr(t, e->args[0]);
            for (size_t i = 1; i < e->args.size(); ++i)
                acc = z3::concat(acc, encodeExpr(t, e->args[i]));
            return acc;
        }

        case Op::Extract:
            return encodeExpr(t, e->args[0]).extract(e->hi(), e->lo());

        case Op::ZExt:
            return resizeBV(encodeExpr(t, e->args[0]), e->sort.width, /*isSigned=*/false);

        case Op::SExt:
            return resizeBV(encodeExpr(t, e->args[0]), e->sort.width, /*isSigned=*/true);

        case Op::IntToReal:
        case Op::RealToIntTrunc:
        case Op::RealToIntRound:
            return encodeDomainBridge(t, e);
    }
    throw std::runtime_error("unsupported IR operator in SMT encoder");
}

} // namespace formalrnm::prover
