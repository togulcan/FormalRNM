// SPDX-License-Identifier: MIT
//
// Searches a design for contradictions that would make every property pass.
#pragma once

#include "check_options.hpp"
#include "ir.hpp"
#include "report.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace formalrnm {

class ConsistencyChecker {
public:
    /// What a search over the cycles `0..depth-1` found out.
    struct Outcome {
        std::optional<uint32_t> conflictCycle; ///< First cycle that no trace can reach.
        std::optional<uint32_t> unknownCycle;  ///< First cycle for which the solver gave up.
    };

    explicit ConsistencyChecker(const ir::TransitionSystem& ts) : ts_(ts) {}

    /// Returns true if the Wire::def / State::init dependency graph contains a cycle. Without
    /// one, the transition relation cannot contradict itself. A wire that reads itself counts
    /// only if one of its bits depends on itself.
    static bool hasCombinationalOrInitCycle(const ir::TransitionSystem& ts);

    /// Checks the assumption-free transition relation `I(s_0) /\ T(s_0..s_t)`.
    Outcome checkTransitionRelation(const CheckOptions& options) const;

    /// Checks whether the `Assume` constraints remain jointly satisfiable.
    Outcome checkAssumptions(const CheckOptions& options) const;

    /// Store an outcome in a report, together with the warnings that it calls for.
    void recordTransitionRelation(const Outcome& outcome, ConsistencyReport& report) const;
    void recordAssumptions(const Outcome& outcome, ConsistencyReport& report) const;

    std::string transitionConflictMessage(uint32_t cycle) const;

private:
    std::string at(uint32_t cycle) const;
    std::string inconclusiveMessage(const std::string& what, uint32_t cycle) const;

    const ir::TransitionSystem& ts_;
};

} // namespace formalrnm
