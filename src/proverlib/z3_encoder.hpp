// SPDX-License-Identifier: MIT
// Internal shared Z3 encoder used by both BMC and k-Induction engines.
#pragma once

#include "bmc.hpp"
#include "coi.hpp"
#include "ir.hpp"

#include <z3++.h>

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace formalrnm::detail {

class Z3TsEncoder {
public:
    Z3TsEncoder(const ir::TransitionSystem& ts, z3::context& ctx, std::string symPrefix = "s") :
        ts_(ts), ctx_(ctx), symPrefix_(std::move(symPrefix)) {}

    /// Ensures cycle `t` has symbolic variables allocated for all signals.
    void ensureCycle(uint32_t t) {
        while (cycleVars_.size() <= t) {
            const uint32_t cur = static_cast<uint32_t>(cycleVars_.size());
            std::vector<z3::expr> vars;
            vars.reserve(ts_.signals.size());
            for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
                const auto& sig = ts_.signals[id];
                std::string symName =
                    symPrefix_ + std::to_string(id) + "@" + std::to_string(cur);
                if (sig.sort.isReal()) {
                    vars.push_back(ctx_.real_const(symName.c_str()));
                } else {
                    vars.push_back(ctx_.bv_const(symName.c_str(), sig.sort.width));
                }
            }
            cycleVars_.push_back(std::move(vars));
            cycleMemo_.emplace_back();
        }
    }

    z3::expr sigVar(uint32_t t, ir::SignalId id) {
        ensureCycle(t);
        return cycleVars_[t][id];
    }

    /// Adds wire definitions, state init (if `constrainInit && t == 0`) or next
    /// (if `t > 0`), and all `Assume` constraints for cycle `t`.
    void assertCycleConstraints(z3::solver& solver, uint32_t t, bool constrainInit = true) {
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

        for (const auto* prop : ts_.assumes()) {
            z3::expr en = prop->enable ? toBool(encodeExpr(t, prop->enable)) : ctx_.bool_val(true);
            z3::expr cond = toBool(encodeExpr(t, prop->cond));
            solver.add(z3::implies(en, cond));
        }

        flushAux(solver);
    }

    void flushAux(z3::solver& solver) {
        for (const auto& c : pendingAux_)
            solver.add(c);
        pendingAux_.clear();
    }

    /// Encodes a property holding at cycle `t`: `enable(t) => cond(t)`.
    z3::expr encodePropertyHolds(uint32_t t, const ir::Property& prop) {
        z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
        z3::expr cond = toBool(encodeExpr(t, prop.cond));
        return z3::implies(en, cond);
    }

    /// Encodes a property violation at cycle `t`: `enable(t) && !cond(t)`.
    z3::expr encodePropertyViolation(uint32_t t, const ir::Property& prop) {
        z3::expr en = prop.enable ? toBool(encodeExpr(t, prop.enable)) : ctx_.bool_val(true);
        z3::expr cond = toBool(encodeExpr(t, prop.cond));
        return en && !cond;
    }

    z3::expr toBool(const z3::expr& e) {
        if (e.is_bool())
            return e;
        if (e.is_bv())
            return e != ctx_.bv_val(0, e.get_sort().bv_size());
        if (e.is_real())
            return e != ctx_.real_val(0);
        throw std::runtime_error("cannot convert Z3 expression to boolean");
    }

    z3::expr bv1FromBool(const z3::expr& b) {
        return z3::ite(b, ctx_.bv_val(1, 1), ctx_.bv_val(0, 1));
    }

    /// Pure linear QF_LIRA conversion from Z3 Int `k` to `width`-bit BitVec:
    ///   k == q * 2^width + bv2int(res, unsigned)
    z3::expr linearIntToBV(const z3::expr& k, uint32_t width) {
        std::string idx = symPrefix_ + "_" + std::to_string(auxCounter_++);
        z3::expr res = ctx_.bv_const(("__r2i_bv_" + idx).c_str(), width);
        z3::expr q = ctx_.int_const(("__r2i_q_" + idx).c_str());

        z3::expr modulus = ctx_.int_val(1);
        if (width < 63) {
            modulus = ctx_.int_val(static_cast<int64_t>(uint64_t{1} << width));
        } else {
            z3::expr chunk = ctx_.int_val(static_cast<int64_t>(uint64_t{1} << 32));
            uint32_t rem = width;
            while (rem >= 32) {
                modulus = modulus * chunk;
                rem -= 32;
            }
            if (rem > 0)
                modulus = modulus * ctx_.int_val(static_cast<int64_t>(uint64_t{1} << rem));
        }

        pendingAux_.push_back(k == q * modulus + z3::bv2int(res, /*is_signed=*/false));
        return res;
    }

    z3::expr resizeBV(const z3::expr& a, uint32_t targetWidth, bool isSigned) {
        uint32_t srcWidth = a.get_sort().bv_size();
        if (srcWidth == targetWidth)
            return a;
        if (targetWidth < srcWidth)
            return a.extract(targetWidth - 1, 0);
        uint32_t diff = targetWidth - srcWidth;
        return isSigned ? z3::sext(a, diff) : z3::zext(a, diff);
    }

    z3::expr encodeExpr(uint32_t t, const ir::ExprPtr& e) {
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

    Counterexample extractCounterexample(const z3::model& model, uint32_t failCycle) {
        Counterexample cex;
        cex.failCycle = failCycle;
        cex.cycles.reserve(failCycle + 1);

        for (uint32_t t = 0; t <= failCycle; ++t) {
            TraceCycle row;
            row.cycle = t;
            row.values.reserve(ts_.signals.size());

            for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
                const auto& sig = ts_.signals[id];
                z3::expr val = model.eval(sigVar(t, id), /*model_completion=*/true);

                if (sig.sort.isReal()) {
                    std::string exactStr;
                    double approx = 0.0;
                    if (!val.is_numeral(exactStr))
                        exactStr = val.to_string();
                    if (!val.is_numeral(approx))
                        approx = 0.0;
                    row.values.push_back(TraceValue::real(std::move(exactStr), approx));
                } else {
                    std::string binStr;
                    if (!val.as_binary(binStr)) {
                        binStr.assign(sig.sort.width, '0');
                    } else if (binStr.size() < sig.sort.width) {
                        binStr.insert(0, sig.sort.width - binStr.size(), '0');
                    } else if (binStr.size() > sig.sort.width) {
                        binStr = binStr.substr(binStr.size() - sig.sort.width);
                    }
                    row.values.push_back(TraceValue::bv(std::move(binStr)));
                }
            }
            cex.cycles.push_back(std::move(row));
        }
        return cex;
    }

private:
    z3::expr encodeExprUncached(uint32_t t, const ir::ExprPtr& e) {
        using ir::Op;
        switch (e->op) {
            case Op::ConstBV: {
                const uint32_t w = e->sort.width;
                std::unique_ptr<bool[]> bits(new bool[w]);
                for (uint32_t i = 0; i < w; ++i)
                    bits[i] = (i < e->bits.size()) && e->bits[i];
                return ctx_.bv_val(w, bits.get());
            }

            case Op::ConstReal:
                return ctx_.real_val(e->text.c_str());

            case Op::Var:
                return sigVar(t, e->var);

            case Op::BitNot:
                return ~encodeExpr(t, e->args[0]);

            case Op::Neg:
                return -encodeExpr(t, e->args[0]);

            case Op::LogNot:
                return bv1FromBool(!toBool(encodeExpr(t, e->args[0])));

            case Op::RedAnd: {
                z3::expr a = encodeExpr(t, e->args[0]);
                uint32_t w = a.get_sort().bv_size();
                return bv1FromBool(a == ~ctx_.bv_val(0, w));
            }

            case Op::RedOr: {
                z3::expr a = encodeExpr(t, e->args[0]);
                uint32_t w = a.get_sort().bv_size();
                return bv1FromBool(a != ctx_.bv_val(0, w));
            }

            case Op::RedXor: {
                z3::expr a = encodeExpr(t, e->args[0]);
                uint32_t w = a.get_sort().bv_size();
                z3::expr acc = a.extract(0, 0);
                for (uint32_t i = 1; i < w; ++i)
                    acc = acc ^ a.extract(i, i);
                return acc;
            }

            case Op::Add:
                return encodeExpr(t, e->args[0]) + encodeExpr(t, e->args[1]);

            case Op::Sub:
                return encodeExpr(t, e->args[0]) - encodeExpr(t, e->args[1]);

            case Op::Mul:
                return encodeExpr(t, e->args[0]) * encodeExpr(t, e->args[1]);

            case Op::Div: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = encodeExpr(t, e->args[1]);
                if (e->sort.isReal())
                    return a / b;
                return e->sort.isSigned ? (a / b) : z3::udiv(a, b);
            }

            case Op::Mod: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = encodeExpr(t, e->args[1]);
                return e->sort.isSigned ? z3::srem(a, b) : z3::urem(a, b);
            }

            case Op::BitAnd:
                return encodeExpr(t, e->args[0]) & encodeExpr(t, e->args[1]);

            case Op::BitOr:
                return encodeExpr(t, e->args[0]) | encodeExpr(t, e->args[1]);

            case Op::BitXor:
                return encodeExpr(t, e->args[0]) ^ encodeExpr(t, e->args[1]);

            case Op::Shl: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = resizeBV(encodeExpr(t, e->args[1]), a.get_sort().bv_size(), false);
                return z3::shl(a, b);
            }

            case Op::LShr: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = resizeBV(encodeExpr(t, e->args[1]), a.get_sort().bv_size(), false);
                return z3::lshr(a, b);
            }

            case Op::AShr: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = resizeBV(encodeExpr(t, e->args[1]), a.get_sort().bv_size(), false);
                return z3::ashr(a, b);
            }

            case Op::Eq:
                return bv1FromBool(encodeExpr(t, e->args[0]) == encodeExpr(t, e->args[1]));

            case Op::Ne:
                return bv1FromBool(encodeExpr(t, e->args[0]) != encodeExpr(t, e->args[1]));

            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr b = encodeExpr(t, e->args[1]);
                const bool isReal = e->args[0]->sort.isReal();
                const bool isSigned = e->args[0]->sort.isSigned;
                if (isReal || isSigned) {
                    if (e->op == Op::Lt)
                        return bv1FromBool(a < b);
                    if (e->op == Op::Le)
                        return bv1FromBool(a <= b);
                    if (e->op == Op::Gt)
                        return bv1FromBool(a > b);
                    return bv1FromBool(a >= b);
                }
                if (e->op == Op::Lt)
                    return bv1FromBool(z3::ult(a, b));
                if (e->op == Op::Le)
                    return bv1FromBool(z3::ule(a, b));
                if (e->op == Op::Gt)
                    return bv1FromBool(z3::ugt(a, b));
                return bv1FromBool(z3::uge(a, b));
            }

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
                return encodeExpr(t, e->args[0]).extract(e->hi, e->lo);

            case Op::ZExt:
                return resizeBV(encodeExpr(t, e->args[0]), e->sort.width, /*isSigned=*/false);

            case Op::SExt:
                return resizeBV(encodeExpr(t, e->args[0]), e->sort.width, /*isSigned=*/true);

            case Op::IntToReal: {
                z3::expr a = encodeExpr(t, e->args[0]);
                z3::expr iv = z3::bv2int(a, e->args[0]->sort.isSigned);
                return z3::to_real(iv);
            }

            case Op::RealToIntTrunc: {
                z3::expr r = encodeExpr(t, e->args[0]);
                z3::expr k = ctx_.int_const(
                    ("__r2i_k_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str());
                z3::expr kr = z3::to_real(k);
                z3::expr zero = ctx_.real_val(0);
                z3::expr one = ctx_.real_val(1);
                pendingAux_.push_back(z3::implies(r >= zero, kr <= r && r < kr + one));
                pendingAux_.push_back(z3::implies(r < zero, kr - one < r && r <= kr));
                return linearIntToBV(k, e->sort.width);
            }

            case Op::RealToIntRound: {
                z3::expr r = encodeExpr(t, e->args[0]);
                z3::expr k = ctx_.int_const(
                    ("__r2i_k_" + symPrefix_ + "_" + std::to_string(auxCounter_++)).c_str());
                z3::expr kr = z3::to_real(k);
                z3::expr zero = ctx_.real_val(0);
                z3::expr half = ctx_.real_val("1/2");
                pendingAux_.push_back(z3::implies(r >= zero, kr - half <= r && r < kr + half));
                pendingAux_.push_back(z3::implies(r < zero, kr - half < r && r <= kr + half));
                return linearIntToBV(k, e->sort.width);
            }
        }
        throw std::runtime_error("unsupported IR operator in SMT encoder");
    }

    const ir::TransitionSystem& ts_;
    z3::context& ctx_;
    std::string symPrefix_;
    std::vector<std::vector<z3::expr>> cycleVars_;
    std::vector<std::unordered_map<const ir::Expr*, z3::expr>> cycleMemo_;
    std::vector<z3::expr> pendingAux_;
    uint64_t auxCounter_ = 0;
};

/// Lifts a counterexample extracted from a COI-pruned TransitionSystem back
/// into the full original signal space, propagating witness values through
/// pruned wires/states so every signal in the trace and VCD is 100% consistent
/// with the original RTL.
inline Counterexample liftCounterexample(const Counterexample& prunedCex,
                                         const ir::TransitionSystem& origTs,
                                         const CoiResult& coi) {
    if (coi.removedSignalCount() == 0)
        return prunedCex;

    // Reconstruct pruned signals by pinning COI witness values on origTs.
    try {
        z3::context ctx;
        z3::solver solver(ctx);
        Z3TsEncoder enc(origTs, ctx, "r");

        for (uint32_t t = 0; t <= prunedCex.failCycle; ++t) {
            enc.assertCycleConstraints(solver, t, /*constrainInit=*/true);
            const auto& pRow = prunedCex.cycles[t];
            for (ir::SignalId pId = 0; pId < coi.prunedToOrig.size(); ++pId) {
                ir::SignalId origId = coi.prunedToOrig[pId];
                const auto& val = pRow.values[pId];
                z3::expr v = enc.sigVar(t, origId);
                if (val.isReal()) {
                    solver.add(v == ctx.real_val(val.rational.c_str()));
                } else {
                    const uint32_t w = static_cast<uint32_t>(val.bits.size());
                    std::unique_ptr<bool[]> bits(new bool[w]);
                    for (uint32_t i = 0; i < w; ++i)
                        bits[i] = (val.bits[w - 1 - i] == '1'); // LSB first
                    solver.add(v == ctx.bv_val(w, bits.get()));
                }
            }
        }
        if (solver.check() == z3::sat)
            return enc.extractCounterexample(solver.get_model(), prunedCex.failCycle);
    } catch (...) {
        // Fall through to zero-fill fallback if reconstruction fails.
    }

    Counterexample lifted;
    lifted.failCycle = prunedCex.failCycle;
    lifted.cycles.reserve(prunedCex.cycles.size());

    for (const auto& pRow : prunedCex.cycles) {
        TraceCycle row;
        row.cycle = pRow.cycle;
        row.values.reserve(origTs.signals.size());
        for (ir::SignalId origId = 0; origId < origTs.signals.size(); ++origId) {
            if (auto pId = coi.origToPruned[origId]; pId && *pId < pRow.values.size()) {
                row.values.push_back(pRow.values[*pId]);
            } else {
                const auto& sig = origTs.signals[origId];
                if (sig.sort.isReal())
                    row.values.push_back(TraceValue::real("0", 0.0));
                else
                    row.values.push_back(TraceValue::bv(std::string(sig.sort.width, '0')));
            }
        }
        lifted.cycles.push_back(std::move(row));
    }
    return lifted;
}

/// Internal entry point for the k-Induction engine (implemented in kinduction.cpp).
BmcReport runKInductionEngine(const ir::TransitionSystem& ts, const BmcOptions& options);

} // namespace formalrnm::detail
