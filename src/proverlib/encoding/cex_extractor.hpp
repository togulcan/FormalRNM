// SPDX-License-Identifier: MIT
// Reads traces from Z3 models.
#pragma once

#include "trace.hpp"
#include "z3_encoder.hpp"

#include <z3++.h>

#include <cstdint>

namespace formalrnm::prover {

class CounterexampleExtractor {
public:
    explicit CounterexampleExtractor(Z3TsEncoder& encoder) : encoder_(encoder) {}

    /// Extracts a typed counterexample trace from `model` for cycles `0..failCycle`.
    Counterexample extract(const z3::model& model, uint32_t failCycle) const;

    /// Extracts a single cycle `encCycle` from `model`, labeling it with `outCycle`.
    TraceCycle extractCycle(const z3::model& model, uint32_t encCycle, uint32_t outCycle) const;

private:
    Z3TsEncoder& encoder_;
};

} // namespace formalrnm::prover
