// SPDX-License-Identifier: MIT
//
// Cone-of-Influence (COI) pruning for ir::TransitionSystem.
//
// Computes the minimal backward slice of signals reachable from a target set
// of assertions (plus assumes, preserving vacuity soundness) and remaps SignalIds
// into a compact TransitionSystem while recording how to lift counterexamples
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

    /// Prunes the transition system to the COI of `targetAssertions`
    /// (or all assertions when empty), retaining all `Assume` properties.
    CoiResult prune(const std::vector<std::string>& targetAssertions = {}) const;

private:
    static void collectExprVars(const ir::ExprPtr& expr, std::vector<bool>& live,
                                std::queue<ir::SignalId>& worklist,
                                std::unordered_set<const ir::Expr*>& visited);

    static ir::ExprPtr remapExpr(const ir::ExprPtr& expr,
                                 const std::vector<std::optional<ir::SignalId>>& origToPruned,
                                 std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo);

    const ir::TransitionSystem& ts_;
};

/// Prunes `ts` to the Cone of Influence of the specified assertion names
/// (or all assertions in `ts` if `targetAssertions` is empty).
CoiResult pruneConeOfInfluence(const ir::TransitionSystem& ts,
                               const std::vector<std::string>& targetAssertions = {});

} // namespace formalrnm
