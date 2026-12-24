// SPDX-License-Identifier: MIT
// Z3's Spacer on one property, with a check of the invariants it finds.
#pragma once

#include "ir.hpp"
#include "solver_limits.hpp"

#include <cstdint>
#include <string>

namespace formalrnm::prover {

enum class SpacerOutcome : uint8_t {
    Safe,         ///< An inductive invariant excludes the goal, and an ordinary solver agrees.
    Reachable,    ///< Spacer claims that the goal is reachable, without a trace.
    Inconclusive, ///< See `SpacerResult::reason`.
};

struct SpacerResult {
    SpacerOutcome outcome = SpacerOutcome::Inconclusive;
    std::string reason;
};

/// Asks Spacer whether the violation of `prop` (or the hit of a cover) is reachable in `ts`.
SpacerResult runSpacer(const ir::TransitionSystem& ts, const ir::Property& prop,
                       const SolverLimits& limits);

} // namespace formalrnm::prover
