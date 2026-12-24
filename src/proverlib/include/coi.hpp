// SPDX-License-Identifier: MIT
//
// Cone-of-Influence (COI) pruning for ir::TransitionSystem.
//
// Computes the minimal backward slice of signals reachable from a target set
// of assertions/covers (plus assumes, preserving vacuity soundness) and remaps
// SignalIds into a compact TransitionSystem while recording how to lift traces
// back to the original signal space.
#pragma once

#include "ir.hpp"

#include <cstddef>
#include <optional>
#include <queue>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace formalrnm {

struct CoiResult {
    ir::TransitionSystem pruned;
    /// Maps pruned SignalId -> original SignalId.
    std::vector<ir::SignalId> prunedToOrig;
    /// Maps original SignalId -> pruned SignalId (nullopt if pruned away).
    std::vector<std::optional<ir::SignalId>> origToPruned;
    size_t originalSignalCount = 0;
    size_t prunedSignalCount = 0;

    size_t removedSignalCount() const { return originalSignalCount - prunedSignalCount; }
};

class CoiPruner {
public:
    explicit CoiPruner(const ir::TransitionSystem& ts);

    /// Prunes the transition system to the COI of `targetProperties`
    /// (assert or cover names; all checkables when empty), retaining all `Assume`s.
    CoiResult prune(const std::vector<std::string>& targetProperties = {}) const;

    /// Prunes to the COI of exactly these properties of the transition system, identified by
    /// address rather than by name, retaining all `Assume`s.
    CoiResult pruneTo(const std::vector<const ir::Property*>& targets) const;

    /// Prunes the transition system to the COI of all `Assume` properties only
    /// (used for standalone assumption consistency checking).
    CoiResult pruneForAssumes() const;

private:
    CoiResult buildResult(const std::vector<const ir::Property*>& keptProps) const;

    static void collectExprVars(const ir::ExprPtr& expr, std::vector<bool>& live,
                                std::queue<ir::SignalId>& worklist,
                                std::unordered_set<const ir::Expr*>& visited);

    static ir::ExprPtr remapExpr(const ir::ExprPtr& expr,
                                 const std::vector<std::optional<ir::SignalId>>& origToPruned,
                                 std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo);

    const ir::TransitionSystem& ts_;
};

/// Prunes `ts` to the Cone of Influence of the specified assertion/cover names
/// (or all checkable properties in `ts` if `targetAssertions` is empty).
CoiResult pruneConeOfInfluence(const ir::TransitionSystem& ts,
                               const std::vector<std::string>& targetAssertions = {});

} // namespace formalrnm
