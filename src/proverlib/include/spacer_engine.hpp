// SPDX-License-Identifier: MIT
//
// Unbounded engine based on Z3's Spacer (IC3/PDR over constrained Horn clauses).
//
// Runs BMC up to `CheckOptions::depth` first, then asks Spacer about every property that BMC
// left open. Spacer is never trusted on its own:
//   - an inductive invariant only counts once an ordinary solver has confirmed it (PROVEN);
//   - a reported violation only counts once BMC has found the trace (FAIL / COVERED).
#pragma once

#include "bmc_engine.hpp"

#include <cstdint>

namespace formalrnm {

class SpacerEngine final : public BmcEngine {
public:
    /// Limit per property when `CheckOptions::timeoutMs` is 0: Spacer may otherwise never stop.
    static constexpr uint32_t kDefaultTimeoutMs = 10000;

    Engine engineKind() const override { return Engine::Spacer; }

protected:
    void run(const ir::TransitionSystem& ts, const Targets& targets, const CheckOptions& options,
             CheckReport& report) const override;
};

} // namespace formalrnm
