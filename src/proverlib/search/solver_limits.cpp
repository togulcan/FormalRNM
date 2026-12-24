// SPDX-License-Identifier: MIT
#include "solver_limits.hpp"

#include <algorithm>
#include <limits>

namespace formalrnm::prover {

void SolverLimits::applyTo(z3::solver& solver) const {
    if (!any())
        return;
    z3::params params(solver.ctx());
    if (timeoutMs > 0)
        params.set("timeout", static_cast<unsigned>(timeoutMs));
    if (rlimit > 0) {
        params.set("rlimit", static_cast<unsigned>(std::min<uint64_t>(
                                 rlimit, std::numeric_limits<unsigned>::max())));
    }
    solver.set(params);
}

} // namespace formalrnm::prover
