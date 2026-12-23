// SPDX-License-Identifier: MIT
//
// Unbounded engine based on Z3's Spacer (IC3/PDR over constrained Horn clauses).
//
// Runs BMC up to `CheckOptions::depth` first, then asks Spacer about every property that BMC
// left open. Spacer is never trusted on its own:
//   - an inductive invariant only counts once an ordinary solver has confirmed it (PROVEN);
//   - a reported violation only counts once BMC has found the trace (FAIL / COVERED).
#pragma once

#include "model_checker.hpp"

namespace formalrnm {

class SpacerEngine final : public ModelChecker {
public:
    /// Limit per property when `CheckOptions::timeoutMs` is 0: Spacer may otherwise never stop.
    static constexpr uint32_t kDefaultTimeoutMs = 10000;

    Engine engineKind() const override { return Engine::Spacer; }
    CheckReport check(const ir::TransitionSystem& ts, const CheckOptions& options) const override;
};

} // namespace formalrnm
