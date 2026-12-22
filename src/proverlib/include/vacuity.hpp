// SPDX-License-Identifier: MIT
//
// Vacuity and assumption consistency checker for FormalRNM transition systems.
#pragma once

#include "ir.hpp"
#include "report.hpp"

#include <cstdint>
#include <optional>

namespace formalrnm {

class VacuityChecker {
public:
    explicit VacuityChecker(const ir::TransitionSystem& ts);

    /// Returns true if the Wire::def / State::init dependency graph contains a cycle.
    static bool hasCombinationalOrInitCycle(const ir::TransitionSystem& ts);

    /// Checks whether the assumption-free transition relation `I(s_0) /\ T(s_0..s_t)`
    /// remains satisfiable across cycles `0..depth-1`. Returns the earliest cycle where
    /// the transition relation itself is UNSAT, or `std::nullopt` if satisfiable.
    std::optional<uint32_t> checkTransitionRelation(uint32_t depth, uint32_t timeoutMs = 0,
                                                    uint64_t rlimit = 0) const;

    /// Checks whether the transition system's `Assume` constraints remain jointly
    /// satisfiable across cycles `0..depth-1`. Returns the earliest conflicting
    /// cycle if UNSAT, or `std::nullopt` if consistent up to `depth`.
    std::optional<uint32_t> checkAssumptions(uint32_t depth, bool enableCoi = true,
                                             uint32_t timeoutMs = 0, uint64_t rlimit = 0) const;

    /// Runs assumption consistency checking and per-assertion trigger reachability
    /// (recording the earliest witness trace for each triggered assertion).
    VacuityReport check(const CheckOptions& options = {}) const;

private:
    const ir::TransitionSystem& ts_;
};

} // namespace formalrnm
