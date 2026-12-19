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
#include <string>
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

/// Prunes `ts` to the Cone of Influence of the specified assertion names
/// (or all assertions in `ts` if `targetAssertions` is empty).
/// All `Assume` properties are retained to guarantee vacuity soundness; wires,
/// states, and inputs outside the backward dependency cone are removed.
CoiResult pruneConeOfInfluence(const ir::TransitionSystem& ts,
                               const std::vector<std::string>& targetAssertions = {});

} // namespace formalrnm
