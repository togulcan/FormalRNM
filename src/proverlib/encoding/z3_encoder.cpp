// SPDX-License-Identifier: MIT
#include "z3_encoder.hpp"

#include "definition_order.hpp"
#include "expr_visitor.hpp"

#include <stdexcept>
#include <utility>

namespace formalrnm::prover {

Z3TsEncoder::Z3TsEncoder(const ir::TransitionSystem& ts, z3::context& ctx, std::string symPrefix,
                         LowBits lowBits) :
    ts_(ts), ctx_(ctx), symPrefix_(std::move(symPrefix)), aux_(symPrefix_),
    bridge_(ctx_, aux_, lowBits) {
    findAutonomousSignals();
}

void Z3TsEncoder::findAutonomousSignals() {
    const auto numSignals = static_cast<ir::SignalId>(ts_.signals.size());
    std::vector<ir::ExprPtr> definitions(numSignals); // at cycle 0
    std::vector<std::vector<ir::SignalId>> readers(numSignals);
    for (ir::SignalId id = 0; id < numSignals; ++id) {
        const auto& sig = ts_.signals[id];
        if (sig.kind != ir::SignalKind::Input)
            definitions[id] = sig.kind == ir::SignalKind::Wire ? sig.def : sig.init;
        ir::VisitedSet visited;
        sig.forEachExpr([&](const ir::ExprPtr& e) {
            ir::forEachVar(e, visited, [&](ir::SignalId read) { readers[read].push_back(id); });
        });
    }
    const auto order = ir::orderDefinitions(definitions);

    std::vector<bool> isAutonomous(numSignals, false);
    for (const auto id : order.acyclic)
        isAutonomous[id] = true;
    std::vector<ir::SignalId> work;
    for (ir::SignalId id = 0; id < numSignals; ++id) {
        if (!isAutonomous[id])
            work.push_back(id);
    }
    while (!work.empty()) {
        const auto id = work.back();
        work.pop_back();
        for (const auto reader : readers[id]) {
            if (isAutonomous[reader]) {
                isAutonomous[reader] = false;
                work.push_back(reader);
            }
        }
    }
    for (const auto id : order.acyclic) {
        if (isAutonomous[id])
            autonomous_.push_back(id);
    }
}

void Z3TsEncoder::computeKnownValues(uint32_t t) {
    // A symbol that has been used already must keep its meaning.
    if (t != numKnownCycles_ || cycles_.size() != t)
        return;
    ++numKnownCycles_;
    const auto compute = [&](ir::SignalId id, const z3::expr& definition) {
        const z3::expr value = definition.simplify();
        if (!value.is_numeral())
            return; // e.g. a division, which is defined by constraints
        cycles_[t].vars[id] = value;
        cycles_[t].isKnown[id] = true;
    };
    cycle(t);
    const auto isState = [&](ir::SignalId id) {
        return ts_.signals[id].kind == ir::SignalKind::State;
    };
    if (t > 0) {
        for (const auto id : autonomous_) {
            if (isState(id)) {
                const auto& next = ts_.signals[id].next;
                compute(id, next ? encodeExpr(t - 1, next) : sigVar(t - 1, id));
            }
        }
    }
    for (const auto id : autonomous_) {
        if (!isState(id))
            compute(id, encodeExpr(t, ts_.signals[id].def));
        else if (t == 0)
            compute(id, encodeExpr(0, ts_.signals[id].init));
    }
}

z3::expr Z3TsEncoder::newVar(uint32_t t, ir::SignalId id) {
    const ir::Sort& sort = ts_.signals[id].sort;
    const std::string name = symPrefix_ + std::to_string(id) + "@" + std::to_string(t);
    return sort.isReal() ? ctx_.real_const(name.c_str()) : ctx_.bv_const(name.c_str(), sort.width);
}

Z3TsEncoder::Cycle& Z3TsEncoder::cycle(uint32_t t) {
    while (cycles_.size() <= t) {
        const auto created = static_cast<uint32_t>(cycles_.size());
        std::vector<z3::expr> vars;
        vars.reserve(ts_.signals.size());
        for (ir::SignalId id = 0; id < ts_.signals.size(); ++id)
            vars.push_back(newVar(created, id));
        cycles_.push_back({std::move(vars), std::vector<bool>(ts_.signals.size()), {}});
    }
    return cycles_[t];
}

z3::expr Z3TsEncoder::sigVar(uint32_t t, ir::SignalId id) { return cycle(t).vars[id]; }

void Z3TsEncoder::assertCycleConstraints(z3::solver& solver, uint32_t t, bool constrainInit,
                                         bool includeAssumes) {
    if (constrainInit)
        computeKnownValues(t);
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        const auto& sig = ts_.signals[id];
        if (cycle(t).isKnown[id])
            continue;
        const z3::expr var = sigVar(t, id);
        if (sig.kind == ir::SignalKind::Wire) {
            if (sig.def)
                solver.add(var == encodeExpr(t, sig.def));
        } else if (sig.kind == ir::SignalKind::State) {
            if (t > 0)
                solver.add(var == (sig.next ? encodeExpr(t - 1, sig.next) : sigVar(t - 1, id)));
            else if (constrainInit && sig.init)
                solver.add(var == encodeExpr(0, sig.init));
        }
    }

    if (includeAssumes) {
        for (const auto* prop : ts_.assumes())
            solver.add(encodePropertyHolds(t, *prop));
    }
    flushAux(solver);
}

void Z3TsEncoder::flushAux(z3::solver& solver) { bridge_.flush(solver); }

z3::expr Z3TsEncoder::encodeCondition(uint32_t t, const ir::ExprPtr& e) {
    return toBool(encodeExpr(t, e));
}

z3::expr Z3TsEncoder::encodeEnable(uint32_t t, const ir::Property& prop) {
    return prop.enable ? encodeCondition(t, prop.enable) : ctx_.bool_val(true);
}

z3::expr Z3TsEncoder::encodePropertyHolds(uint32_t t, const ir::Property& prop) {
    const z3::expr enable = encodeEnable(t, prop);
    return z3::implies(enable, encodeCondition(t, prop.cond));
}

z3::expr Z3TsEncoder::encodePropertyViolation(uint32_t t, const ir::Property& prop) {
    const z3::expr enable = encodeEnable(t, prop);
    return enable && !encodeCondition(t, prop.cond);
}

z3::expr Z3TsEncoder::encodePropertyTrigger(uint32_t t, const ir::Property& prop) {
    const z3::expr enable = encodeEnable(t, prop);
    return prop.antecedent ? enable && encodeCondition(t, prop.antecedent) : enable;
}

z3::expr Z3TsEncoder::encodeCoverHit(uint32_t t, const ir::Property& prop) {
    const z3::expr enable = encodeEnable(t, prop);
    const z3::expr cond = encodeCondition(t, prop.cond);
    return (prop.antecedent ? enable && encodeCondition(t, prop.antecedent) : enable) && cond;
}

z3::expr Z3TsEncoder::encodeExpr(uint32_t t, const ir::ExprPtr& e) {
    if (!e)
        throw std::runtime_error("null IR expression encountered during SMT encoding");
    auto& memo = cycle(t).memo;
    if (auto it = memo.find(e.get()); it != memo.end())
        return it->second;
    z3::expr res = encodeExprUncached(t, *e);
    memo.emplace(e.get(), res);
    return res;
}

// Named operands fix the order in which terms are created. Z3 numbers them in that order, which
// decides among equally good models: without it, traces would depend on the compiler.
z3::expr Z3TsEncoder::encodeExprUncached(uint32_t t, const ir::Expr& e) {
    using ir::Op;
    auto arg = [&](size_t i) { return encodeExpr(t, e.args[i]); };

    switch (e.op) {
        case Op::ConstBV:
        case Op::ConstReal:
            return encodeConst(ctx_, e);

        case Op::Var:
            return sigVar(t, e.var());

        case Op::BitNot:
        case Op::Neg:
        case Op::LogNot:
        case Op::RedAnd:
        case Op::RedOr:
        case Op::RedXor:
            return encodeUnary(e.op, arg(0));

        case Op::Add:
        case Op::Sub:
        case Op::Mul:
        case Op::Div:
        case Op::Mod: {
            const z3::expr a = arg(0);
            return encodeArith(e, a, arg(1), aux_);
        }

        case Op::BitAnd:
        case Op::BitOr:
        case Op::BitXor: {
            const z3::expr a = arg(0);
            return encodeBitwise(e.op, a, arg(1));
        }

        case Op::Shl:
        case Op::LShr:
        case Op::AShr: {
            const z3::expr a = arg(0);
            return encodeShift(e.op, a, arg(1), e.args[0]->sort.isSigned);
        }

        case Op::Eq:
        case Op::Ne:
        case Op::Lt:
        case Op::Le:
        case Op::Gt:
        case Op::Ge: {
            const z3::expr a = arg(0);
            return encodeCompare(e.op, a, arg(1), e.args[0]->sort.isSigned);
        }

        case Op::LogAnd: {
            const z3::expr a = toBool(arg(0));
            return bv1FromBool(a && toBool(arg(1)));
        }

        case Op::LogOr: {
            const z3::expr a = toBool(arg(0));
            return bv1FromBool(a || toBool(arg(1)));
        }

        case Op::Ite: {
            const z3::expr whenFalse = arg(2);
            const z3::expr whenTrue = arg(1);
            return z3::ite(toBool(arg(0)), whenTrue, whenFalse);
        }

        case Op::Concat: {
            z3::expr acc = arg(0);
            for (size_t i = 1; i < e.args.size(); ++i)
                acc = z3::concat(acc, arg(i));
            return acc;
        }

        case Op::Extract:
            return arg(0).extract(e.hi(), e.lo());

        case Op::ZExt:
            return resizeBV(arg(0), e.sort.width, /*isSigned=*/false);

        case Op::SExt:
            return resizeBV(arg(0), e.sort.width, /*isSigned=*/true);

        case Op::IntToReal:
            return RealIntBridge::intToReal(arg(0), e.args[0]->sort.isSigned);

        case Op::RealToIntTrunc:
        case Op::RealToIntRound:
            return bridge_.realToInt(e.op, arg(0), e.sort.width);
    }
    throw std::runtime_error("unsupported IR operator in SMT encoder");
}

} // namespace formalrnm::prover
