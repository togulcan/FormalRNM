// SPDX-License-Identifier: MIT
// Internal counterexample extraction and COI witness lifting.
#pragma once

#include "coi.hpp"
#include "report.hpp"
#include "z3_encoder.hpp"

#include <z3++.h>

#include <cstdint>
#include <string>
#include <vector>

namespace formalrnm::prover {

class CounterexampleExtractor {
public:
    explicit CounterexampleExtractor(Z3TsEncoder& encoder);

    /// Extracts a typed counterexample trace from `model` for cycles `0..failCycle`.
    Counterexample extract(const z3::model& model, uint32_t failCycle) const;

    /// Extracts a single cycle `encCycle` from `model`, labeling it with `outCycle`.
    TraceCycle extractCycle(const z3::model& model, uint32_t encCycle, uint32_t outCycle) const;

    /// Lifts a counterexample extracted from a COI-pruned TransitionSystem back
    /// into the full original signal space so pruned wires/states remain consistent.
    /// If reconstruction fails and falls back to zero-filling, appends a diagnostic
    /// warning to `warnings` (when non-null).
    static Counterexample lift(const Counterexample& prunedCex,
                               const ir::TransitionSystem& origTs, const CoiResult& coi,
                               std::vector<std::string>* warnings = nullptr);

private:
    Z3TsEncoder& encoder_;
};

} // namespace formalrnm::prover
