// SPDX-License-Identifier: MIT
// Internal shared Z3 encoder used by BMC, k-Induction, and CEX lifting.
#pragma once

#include "ir.hpp"

#include <z3++.h>

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace formalrnm::prover {

class Z3TsEncoder {
public:
    Z3TsEncoder(const ir::TransitionSystem& ts, z3::context& ctx, std::string symPrefix = "s");

    const ir::TransitionSystem& ts() const { return ts_; }

    /// Ensures cycle `t` has symbolic variables allocated for all signals.
    void ensureCycle(uint32_t t);

    z3::expr sigVar(uint32_t t, ir::SignalId id);

    /// Adds wire definitions, state init (if `constrainInit && t == 0`) or next
    /// (if `t > 0`), and optionally all `Assume` constraints for cycle `t`.
    void assertCycleConstraints(z3::solver& solver, uint32_t t, bool constrainInit = true,
                                bool includeAssumes = true);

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
    z3::expr toBool(const z3::expr& e);
    z3::expr bv1FromBool(const z3::expr& b);

private:
    z3::expr encodeExprUncached(uint32_t t, const ir::ExprPtr& e);
    z3::expr encodeConst(const ir::ExprPtr& e);
    z3::expr encodeUnary(uint32_t t, const ir::ExprPtr& e);
    z3::expr encodeBinaryArith(uint32_t t, const ir::ExprPtr& e);
    z3::expr encodeBitwiseAndShift(uint32_t t, const ir::ExprPtr& e);
    z3::expr encodeCompare(uint32_t t, const ir::ExprPtr& e);
    z3::expr encodeDomainBridge(uint32_t t, const ir::ExprPtr& e);

    /// Pure linear QF_LIRA conversion from Z3 Int `k` to `width`-bit BitVec.
    z3::expr linearIntToBV(const z3::expr& k, uint32_t width);
    z3::expr resizeBV(const z3::expr& a, uint32_t targetWidth, bool isSigned);

    struct BridgeKey {
        ir::Op op;
        unsigned z3ArgId = 0;
        bool operator==(const BridgeKey&) const = default;
    };

    struct BridgeKeyHash {
        size_t operator()(const BridgeKey& k) const noexcept {
            size_t h = std::hash<uint8_t>{}(static_cast<uint8_t>(k.op));
            return h ^ (std::hash<unsigned>{}(k.z3ArgId) + 0x9e3779b97f4a7c15ULL + (h << 6) +
                        (h >> 2));
        }
    };

    struct CachedBridge {
        z3::expr kInt;
        uint32_t widestWidth = 0;
        std::optional<z3::expr> widestBv;
    };

    const ir::TransitionSystem& ts_;
    z3::context& ctx_;
    std::string symPrefix_;
    std::vector<std::vector<z3::expr>> cycleVars_;
    std::vector<std::unordered_map<const ir::Expr*, z3::expr>> cycleMemo_;
    std::vector<std::unordered_map<BridgeKey, CachedBridge, BridgeKeyHash>> cycleBridgeMemo_;
    std::vector<z3::expr> pendingAux_;
    uint64_t auxCounter_ = 0;
};

} // namespace formalrnm::prover
