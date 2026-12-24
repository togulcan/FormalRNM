// SPDX-License-Identifier: MIT
// Resource limits of a Z3 solver.
#pragma once

#include "check_options.hpp"

#include <z3++.h>

#include <cstdint>

namespace formalrnm::prover {

/// Limits per solver call. 0 means unlimited.
struct SolverLimits {
    uint32_t timeoutMs = 0;
    uint64_t rlimit = 0;

    static SolverLimits of(const CheckOptions& options) {
        return {options.timeoutMs, options.rlimit};
    }

    bool any() const { return timeoutMs > 0 || rlimit > 0; }
    void applyTo(z3::solver& solver) const;
};

} // namespace formalrnm::prover
