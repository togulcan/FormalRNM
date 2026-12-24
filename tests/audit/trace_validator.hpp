// SPDX-License-Identifier: MIT
//
// Concrete evaluation of the IR, and replay of traces against it, independent of Z3.
#pragma once

#include "exact_arith.hpp"

#include "ir.hpp"
#include "report.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace formalrnm::audit {

using namespace formalrnm::ir;

struct ExactVal {
    Sort sort;
    std::vector<bool> bits; ///< LSB-first for BitVec.
    BigRat real;            ///< Exact rational for Real.

    static ExactVal bv(std::vector<bool> lsbBits, bool isSigned) {
        ExactVal v;
        v.sort = Sort::bv(static_cast<uint32_t>(lsbBits.size()), isSigned);
        v.bits = std::move(lsbBits);
        return v;
    }

    static ExactVal boolean(bool b) { return bv(std::vector<bool>{b}, false); }

    static ExactVal makeReal(BigRat r) {
        ExactVal v;
        v.sort = Sort::real();
        v.real = std::move(r);
        return v;
    }

    static ExactVal fromTraceValue(const TraceValue& tv, const Sort& sort) {
        if (sort.isReal())
            return makeReal(BigRat::parse(tv.rational));
        std::vector<bool> lsb(sort.width, false);
        // TraceValue::bits is MSB-first.
        for (uint32_t i = 0; i < sort.width && i < tv.bits.size(); ++i)
            lsb[i] = (tv.bits[tv.bits.size() - 1 - i] == '1');
        return bv(std::move(lsb), sort.isSigned);
    }

    bool toBool() const {
        if (sort.isReal())
            return !real.isZero();
        for (bool b : bits) {
            if (b)
                return true;
        }
        return false;
    }

    bool valueEquals(const ExactVal& o) const {
        if (sort.kind != o.sort.kind)
            return false;
        if (sort.isReal())
            return real == o.real;
        return bits == o.bits;
    }

    std::string str() const {
        if (sort.isReal())
            return real.str();
        std::string s = std::to_string(bits.size()) + "'b";
        for (size_t i = bits.size(); i-- > 0;)
            s.push_back(bits[i] ? '1' : '0');
        return s;
    }
};

class TraceValidator {
public:
    explicit TraceValidator(const TransitionSystem& ts) : ts_(ts) {}

    /// Evaluates an IR expression concretely at `cycle` using `row.values`.
    /// Returns `std::nullopt` only if a runtime division/modulo by zero occurred
    /// (uninterpreted in SMT-LIB).
    std::optional<ExactVal> eval(const ExprPtr& e, const TraceCycle& row) const {
        if (!e)
            return ExactVal::boolean(true);

        switch (e->op) {
            case Op::ConstBV:
                return ExactVal::bv(e->bits(), e->sort.isSigned);

            case Op::ConstReal:
                return ExactVal::makeReal(BigRat::parse(e->text()));

            case Op::Var: {
                if (e->var() >= row.values.size())
                    throw std::runtime_error("signal id out of range in trace");
                return ExactVal::fromTraceValue(row.values[e->var()], ts_.signals[e->var()].sort);
            }

            case Op::LogNot: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                return ExactVal::boolean(!a->toBool());
            }
            case Op::BitNot: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                std::vector<bool> out(a->bits.size());
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] = !a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }
            case Op::Neg: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                if (e->sort.isReal())
                    return ExactVal::makeReal(-a->real);
                BigInt v = BigInt::fromBits(a->bits, a->sort.isSigned);
                return ExactVal::bv((-v).toBits(e->sort.width), e->sort.isSigned);
            }
            case Op::RedAnd: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool all1 = true;
                for (bool b : a->bits)
                    all1 = all1 && b;
                return ExactVal::boolean(all1);
            }
            case Op::RedOr: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                return ExactVal::boolean(a->toBool());
            }
            case Op::RedXor: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool p = false;
                for (bool b : a->bits)
                    p = p ^ b;
                return ExactVal::boolean(p);
            }

            case Op::LogAnd: {
                auto l = eval(e->args[0], row);
                if (l && !l->toBool())
                    return ExactVal::boolean(false);
                auto r = eval(e->args[1], row);
                if (r && !r->toBool())
                    return ExactVal::boolean(false);
                if (!l || !r)
                    return std::nullopt;
                return ExactVal::boolean(true);
            }
            case Op::LogOr: {
                auto l = eval(e->args[0], row);
                if (l && l->toBool())
                    return ExactVal::boolean(true);
                auto r = eval(e->args[1], row);
                if (r && r->toBool())
                    return ExactVal::boolean(true);
                if (!l || !r)
                    return std::nullopt;
                return ExactVal::boolean(false);
            }

            case Op::Ite: {
                auto c = eval(e->args[0], row);
                if (!c)
                    return std::nullopt;
                return eval(c->toBool() ? e->args[1] : e->args[2], row);
            }

            case Op::Add:
            case Op::Sub:
            case Op::Mul:
            case Op::Div:
            case Op::Mod: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                if (e->sort.isReal()) {
                    if (e->op == Op::Add) return ExactVal::makeReal(l->real + r->real);
                    if (e->op == Op::Sub) return ExactVal::makeReal(l->real - r->real);
                    if (e->op == Op::Mul) return ExactVal::makeReal(l->real * r->real);
                    if (e->op == Op::Div) {
                        if (r->real.isZero())
                            return std::nullopt;
                        return ExactVal::makeReal(l->real / r->real);
                    }
                    throw std::runtime_error("Mod on Real sort");
                }
                BigInt lv = BigInt::fromBits(l->bits, e->sort.isSigned);
                BigInt rv = BigInt::fromBits(r->bits, e->sort.isSigned);
                if (e->op == Op::Add)
                    return ExactVal::bv((lv + rv).toBits(e->sort.width), e->sort.isSigned);
                if (e->op == Op::Sub)
                    return ExactVal::bv((lv - rv).toBits(e->sort.width), e->sort.isSigned);
                if (e->op == Op::Mul)
                    return ExactVal::bv((lv * rv).toBits(e->sort.width), e->sort.isSigned);
                if (rv.isZero())
                    return std::nullopt;
                auto [qAbs, rAbs] = BigInt::divModAbs(lv, rv);
                if (e->op == Op::Div) {
                    BigInt q = (lv.isNeg() != rv.isNeg()) ? -qAbs : qAbs;
                    return ExactVal::bv(q.toBits(e->sort.width), e->sort.isSigned);
                }
                // Remainder has sign of dividend (Z3 srem / SV % semantics).
                BigInt rem = lv.isNeg() ? -rAbs : rAbs;
                return ExactVal::bv(rem.toBits(e->sort.width), e->sort.isSigned);
            }

            case Op::BitAnd:
            case Op::BitOr:
            case Op::BitXor: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                std::vector<bool> out(e->sort.width, false);
                for (uint32_t i = 0; i < e->sort.width; ++i) {
                    bool lb = i < l->bits.size() && l->bits[i];
                    bool rb = i < r->bits.size() && r->bits[i];
                    if (e->op == Op::BitAnd) out[i] = lb && rb;
                    else if (e->op == Op::BitOr) out[i] = lb || rb;
                    else out[i] = lb ^ rb;
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Shl:
            case Op::LShr:
            case Op::AShr: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                // IEEE 1800 §11.4.10: shift amount is unsigned (full width, never truncated to
                // LHS width) and `>>>` sign-fills ONLY when the left operand is signed.
                BigInt shAmt = BigInt::fromBits(r->bits, /*isSigned=*/false);
                uint32_t w = e->sort.width;
                bool isSignedArith = (e->op == Op::AShr) && e->args[0]->sort.isSigned;
                bool signBit = !l->bits.empty() && l->bits.back();
                std::vector<bool> out(w, isSignedArith ? signBit : false);
                if (shAmt < BigInt::fromUint64(w)) {
                    uint32_t shift = 0;
                    for (uint32_t i = 0; i < 32 && i < r->bits.size(); ++i) {
                        if (r->bits[i])
                            shift |= (uint32_t{1} << i);
                    }
                    if (e->op == Op::Shl) {
                        for (uint32_t i = shift; i < w; ++i)
                            out[i] = l->bits[i - shift];
                    } else {
                        for (uint32_t i = 0; i + shift < w; ++i)
                            out[i] = l->bits[i + shift];
                    }
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Eq:
            case Op::Ne:
            case Op::Lt:
            case Op::Le:
            case Op::Gt:
            case Op::Ge: {
                auto l = eval(e->args[0], row);
                auto r = eval(e->args[1], row);
                if (!l || !r)
                    return std::nullopt;
                if (e->op == Op::Eq)
                    return ExactVal::boolean(l->valueEquals(*r));
                if (e->op == Op::Ne)
                    return ExactVal::boolean(!l->valueEquals(*r));
                bool res = false;
                if (e->args[0]->sort.isReal()) {
                    if (e->op == Op::Lt) res = l->real < r->real;
                    else if (e->op == Op::Le) res = l->real <= r->real;
                    else if (e->op == Op::Gt) res = l->real > r->real;
                    else res = l->real >= r->real;
                } else {
                    bool isSigned = e->args[0]->sort.isSigned;
                    BigInt lv = BigInt::fromBits(l->bits, isSigned);
                    BigInt rv = BigInt::fromBits(r->bits, isSigned);
                    if (e->op == Op::Lt) res = lv < rv;
                    else if (e->op == Op::Le) res = lv <= rv;
                    else if (e->op == Op::Gt) res = lv > rv;
                    else res = lv >= rv;
                }
                return ExactVal::boolean(res);
            }

            case Op::Concat: {
                // args are MSB first; bits are LSB first.
                std::vector<bool> out;
                out.reserve(e->sort.width);
                for (size_t i = e->args.size(); i-- > 0;) {
                    auto p = eval(e->args[i], row);
                    if (!p)
                        return std::nullopt;
                    out.insert(out.end(), p->bits.begin(), p->bits.end());
                }
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::Extract: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                std::vector<bool> out(e->hi() - e->lo() + 1, false);
                for (uint32_t i = e->lo(); i <= e->hi(); ++i)
                    out[i - e->lo()] = a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::ZExt:
            case Op::SExt: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                bool fill = (e->op == Op::SExt) && !a->bits.empty() && a->bits.back();
                std::vector<bool> out(e->sort.width, fill);
                for (uint32_t i = 0; i < e->sort.width && i < a->bits.size(); ++i)
                    out[i] = a->bits[i];
                return ExactVal::bv(std::move(out), e->sort.isSigned);
            }

            case Op::IntToReal: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt v = BigInt::fromBits(a->bits, e->args[0]->sort.isSigned);
                return ExactVal::makeReal(BigRat(v));
            }

            case Op::RealToIntTrunc: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt k = a->real.truncToInt();
                return ExactVal::bv(k.toBits(e->sort.width), e->sort.isSigned);
            }

            case Op::RealToIntRound: {
                auto a = eval(e->args[0], row);
                if (!a)
                    return std::nullopt;
                BigInt k = a->real.roundHalfAwayFromZero();
                return ExactVal::bv(k.toBits(e->sort.width), e->sort.isSigned);
            }
        }
        throw std::runtime_error("unhandled IR op in TraceValidator");
    }

    enum class TraceKind { AssertFail, CoverHit, TriggerWitness };

    /// Independently validates that `cex` satisfies every wire, state init/next,
    /// assumption, and target property condition on `ts_`. Returns empty string on
    /// success or a diagnostic message on mismatch.
    std::string validate(const Counterexample& cex, const Property& targetProp,
                         TraceKind kind) const {
        if (cex.hasUnknownSignals)
            return "trace has unknown values and cannot be replayed";
        if (cex.cycles.size() != cex.failCycle + 1)
            return "trace length mismatch: expected " + std::to_string(cex.failCycle + 1) +
                   ", got " + std::to_string(cex.cycles.size());

        for (uint32_t t = 0; t <= cex.failCycle; ++t) {
            const auto& row = cex.cycles[t];
            if (row.cycle != t)
                return "cycle index mismatch at t=" + std::to_string(t);
            if (row.values.size() != ts_.signals.size())
                return "signal count mismatch at t=" + std::to_string(t);

            // 1. Validate every Wire definition.
            for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                const auto& sig = ts_.signals[id];
                if (sig.kind != SignalKind::Wire || !sig.def)
                    continue;
                auto expected = eval(sig.def, row);
                if (!expected)
                    continue; // div-by-zero uninterpreted in SMT
                auto actual = ExactVal::fromTraceValue(row.values[id], sig.sort);
                if (!expected->valueEquals(actual)) {
                    return "wire mismatch for '" + sig.name + "' at cycle " + std::to_string(t) +
                           ": expected " + expected->str() + ", trace has " + actual.str();
                }
            }

            // 2. Validate every State init at cycle 0.
            if (t == 0) {
                for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                    const auto& sig = ts_.signals[id];
                    if (sig.kind != SignalKind::State || !sig.init)
                        continue;
                    auto expected = eval(sig.init, row);
                    if (!expected)
                        continue;
                    auto actual = ExactVal::fromTraceValue(row.values[id], sig.sort);
                    if (!expected->valueEquals(actual)) {
                        return "state init mismatch for '" + sig.name + "': expected " +
                               expected->str() + ", trace has " + actual.str();
                    }
                }
            }

            // 3. Validate every State transition t -> t+1.
            if (t < cex.failCycle) {
                const auto& nextRow = cex.cycles[t + 1];
                for (SignalId id = 0; id < ts_.signals.size(); ++id) {
                    const auto& sig = ts_.signals[id];
                    if (sig.kind != SignalKind::State || !sig.next)
                        continue;
                    auto expected = eval(sig.next, row);
                    if (!expected)
                        continue;
                    auto actual = ExactVal::fromTraceValue(nextRow.values[id], sig.sort);
                    if (!expected->valueEquals(actual)) {
                        return "state next mismatch for '" + sig.name + "' at cycle " +
                               std::to_string(t) + "->" + std::to_string(t + 1) + ": expected " +
                               expected->str() + ", trace has " + actual.str();
                    }
                }
            }

            // 4. Validate every Assume property holds at cycle t.
            for (const auto* a : ts_.assumes()) {
                auto en = a->enable ? eval(a->enable, row) : std::optional<ExactVal>(ExactVal::boolean(true));
                if (en && !en->toBool())
                    continue;
                auto cond = eval(a->cond, row);
                if (en && en->toBool() && cond && !cond->toBool()) {
                    return "assume '" + a->name + "' violated at cycle " + std::to_string(t);
                }
            }

            // 5. Validate target property behavior at cycle t.
            auto en = targetProp.enable ? eval(targetProp.enable, row)
                                        : std::optional<ExactVal>(ExactVal::boolean(true));
            auto ant = targetProp.antecedent ? eval(targetProp.antecedent, row)
                                             : std::optional<ExactVal>(ExactVal::boolean(true));
            auto cond = eval(targetProp.cond, row);

            if (kind == TraceKind::AssertFail) {
                bool violated = en && en->toBool() && cond && !cond->toBool();
                if (t < cex.failCycle && violated) {
                    return "assert '" + targetProp.name +
                           "' already violated earlier at cycle " + std::to_string(t) +
                           " (reported failCycle=" + std::to_string(cex.failCycle) + ")";
                }
                if (t == cex.failCycle && !violated) {
                    return "assert '" + targetProp.name + "' is NOT violated at reported failCycle " +
                           std::to_string(t);
                }
            } else if (kind == TraceKind::CoverHit) {
                bool hit = en && en->toBool() && ant && ant->toBool() && cond && cond->toBool();
                if (t < cex.failCycle && hit) {
                    return "cover '" + targetProp.name + "' already hit earlier at cycle " +
                           std::to_string(t) + " (reported cycle=" + std::to_string(cex.failCycle) +
                           ")";
                }
                if (t == cex.failCycle && !hit) {
                    return "cover '" + targetProp.name + "' is NOT hit at reported cycle " +
                           std::to_string(t);
                }
            } else if (kind == TraceKind::TriggerWitness) {
                bool trig = en && en->toBool() && ant && ant->toBool();
                if (t == cex.failCycle && !trig) {
                    return "vacuity trigger for '" + targetProp.name +
                           "' is NOT true at reported witness cycle " + std::to_string(t);
                }
            }
        }
        return {};
    }

private:
    const TransitionSystem& ts_;
};

} // namespace formalrnm::audit
