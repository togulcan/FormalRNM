// SPDX-License-Identifier: MIT
// Shared incremental SMT unrolling session for proverlib.
#pragma once

#include "cex_extractor.hpp"
#include "solver_limits.hpp"
#include "trace.hpp"
#include "z3_encoder.hpp"

#include <z3++.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace formalrnm::prover {

/// Result of a single push/add/check/pop goal query inside an `UnrollingSession`.
struct GoalCheckResult {
    z3::check_result status = z3::unknown;
    std::optional<Counterexample> trace;
    std::string unknownReason;
};

/// Owns a Z3 context, configured `simple_solver`, `Z3TsEncoder`, and
/// `CounterexampleExtractor` for incremental cycle-by-cycle unrolling.
/// Shared by `BmcEngine`, `KInductionEngine`, and `VacuityChecker`.
class UnrollingSession {
public:
    UnrollingSession(const ir::TransitionSystem& ts, const SolverLimits& limits,
                     std::string symPrefix);

    /// Unrolls cycle `t` (wire defs, state init/next, optional assumptions, and aux constraints).
    void step(uint32_t t, bool constrainInit, bool includeAssumes = true);

    /// Permits cycles without any input change in event-driven systems. They are skipped by
    /// default, but consistency checks must not mistake "nothing can change" for a conflict.
    void allowIdleCycles() { skipIdleCycles_ = false; }

    /// Checks satisfiability of the accumulated transition + assumption constraints.
    z3::check_result checkConsistent();

    /// Evaluates `goal` under push/pop at cycle `t`, optionally extracting a trace on SAT.
    GoalCheckResult checkGoal(const z3::expr& goal, uint32_t t, bool extractTrace);

    /// Permanently adds `constraint` (and flushes any pending aux constraints).
    void addConstraint(const z3::expr& constraint);

    /// Adds simple-path constraints asserting that the full state vector at cycle `k`
    /// differs from every earlier cycle `0 <= j < k`. No-op if the system is stateless.
    void assertDistinctFromPrevious(uint32_t k);

    bool hasState() const { return !stateIds_.empty(); }
    uint32_t effectiveDepth(uint32_t requestedDepth) const;

    Z3TsEncoder& encoder() { return encoder_; }
    z3::context& ctx() { return ctx_; }

private:
    const ir::TransitionSystem& ts_;
    z3::context ctx_;
    z3::solver solver_;
    Z3TsEncoder encoder_;
    CounterexampleExtractor extractor_;
    bool skipIdleCycles_;
    std::vector<ir::SignalId> stateIds_;
};

} // namespace formalrnm::prover
