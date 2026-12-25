// SPDX-License-Identifier: MIT
// Internal shared Z3 encoder used by BMC, k-Induction, and CEX lifting.
#pragma once

#include "ir.hpp"
#include "real_int_bridge.hpp"
#include "z3_ops.hpp"

#include <z3++.h>

#include <cstdint>
#include <deque>
#include <string>
#include <unordered_map>
#include <vector>

namespace formalrnm::prover {

class Z3TsEncoder {
public:
    Z3TsEncoder(const ir::TransitionSystem& ts, z3::context& ctx, std::string symPrefix = "s",
                LowBits lowBits = LowBits::Linear);

    Z3TsEncoder(const Z3TsEncoder&) = delete;
    Z3TsEncoder& operator=(const Z3TsEncoder&) = delete;

    const ir::TransitionSystem& ts() const { return ts_; }

    /// The symbol of signal `id` at cycle `t`, or its value if that is known.
    z3::expr sigVar(uint32_t t, ir::SignalId id);

    /// Adds wire definitions, state init (if `constrainInit && t == 0`) or next
    /// (if `t > 0`), and optionally all `Assume` constraints for cycle `t`.
    void assertCycleConstraints(z3::solver& solver, uint32_t t, bool constrainInit = true,
                                bool includeAssumes = true);

    /// Adds the constraints that define auxiliary symbols of expressions encoded so far.
    void flushAux(z3::solver& solver);

    /// Encodes a property holding at cycle `t`: `enable(t) => cond(t)`.
    z3::expr encodePropertyHolds(uint32_t t, const ir::Property& prop);

    /// Encodes a property violation at cycle `t`: `enable(t) && !cond(t)`.
    z3::expr encodePropertyViolation(uint32_t t, const ir::Property& prop);

    /// Encodes a non-vacuous cover hit at cycle `t`:
    /// `enable(t) && [antecedent(t) &&] cond(t)`.
    z3::expr encodeCoverHit(uint32_t t, const ir::Property& prop);

    /// Encodes a property trigger (non-vacuous activation) at cycle `t`:
    /// `enable(t) && [antecedent(t)]`.
    z3::expr encodePropertyTrigger(uint32_t t, const ir::Property& prop);

    z3::expr encodeExpr(uint32_t t, const ir::ExprPtr& e);

private:
    /// The symbols and encoded expressions of one cycle.
    struct Cycle {
        std::vector<z3::expr> vars; ///< One symbol or known value per signal.
        std::vector<bool> isKnown;  ///< Per signal.
        std::unordered_map<const ir::Expr*, z3::expr> memo;
    };

    /// Finds the signals that depend on neither inputs nor uninitialized registers.
    void findAutonomousSignals();
    /// Replaces the symbols of these signals at cycle `t` by their values. The solver could derive
    /// them, but only after a costly encoding of e.g. each counter value.
    void computeKnownValues(uint32_t t);
    Cycle& cycle(uint32_t t);
    z3::expr newVar(uint32_t t, ir::SignalId id);
    z3::expr encodeExprUncached(uint32_t t, const ir::Expr& e);
    /// `enable(t)`, or true for a property without one.
    z3::expr encodeEnable(uint32_t t, const ir::Property& prop);
    /// `e != 0` at cycle `t`.
    z3::expr encodeCondition(uint32_t t, const ir::ExprPtr& e);

    const ir::TransitionSystem& ts_;
    z3::context& ctx_;
    std::string symPrefix_;
    AuxNames aux_;
    RealIntBridge bridge_;
    std::vector<ir::SignalId> autonomous_; ///< Each one after those that its definition reads.
    uint32_t numKnownCycles_ = 0;          ///< The first cycles have known values.
    std::deque<Cycle> cycles_; ///< A deque, because encoding a cycle may add another one.
};

} // namespace formalrnm::prover
