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
    /// Reconstruction is cosmetic, so it is bounded: `timeoutMs` in total, or
    /// `kDefaultLiftTimeoutMs` when 0. If it fails, pruned signals are marked unknown and a
    /// diagnostic warning is appended to `warnings` (when non-null).
    static constexpr uint32_t kDefaultLiftTimeoutMs = 10000;
    static Counterexample lift(const Counterexample& prunedCex,
                               const ir::TransitionSystem& origTs, const CoiResult& coi,
                               std::vector<std::string>* warnings = nullptr,
                               uint32_t timeoutMs = 0);

private:
    Z3TsEncoder& encoder_;
};

} // namespace formalrnm::prover
