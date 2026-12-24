// SPDX-License-Identifier: MIT
#include "kinduction_engine.hpp"

#include "parallel.hpp"
#include "property_search.hpp"
#include "unrolling_session.hpp"

#include <string>
#include <utility>

namespace formalrnm {

namespace {

using prover::SolverLimits;
using prover::UnrollingSession;

/// The proof of one assertion by induction over its last k cycles.
class InductionProof {
public:
    InductionProof(const ir::TransitionSystem& ts, const ir::Property& prop,
                   const CheckOptions& options) :
        options_(options),
        search_(ts, prop, options, options.enableCoi),
        base_(search_.target().ts(), SolverLimits::of(options), "b"),
        induction_(search_.target().ts(), SolverLimits::of(options), "i") {}

    PropertyResult run() {
        for (uint32_t k = 0; k < options_.depth; ++k) {
            // Base case: no violation at cycle k of a run from the initial state.
            base_.step(k, /*constrainInit=*/true);
            search_.step(base_, k);
            if (search_.decided() || inductiveStep(k))
                return search_.finish();
        }
        // No counterexample found within `depth`, but induction did not close.
        search_.result().detail = "bounded pass (k-induction inconclusive up to k=" +
                                  std::to_string(options_.depth - 1) + ")";
        return search_.finish();
    }

private:
    /// Tries to conclude P(k) from P(0..k-1) in any k+1 consecutive cycles, wherever they start.
    /// Returns true if that settles the result.
    bool inductiveStep(uint32_t k) {
        induction_.step(k, /*constrainInit=*/false);
        if (options_.simplePath && k > 0 && induction_.hasState()) {
            // Simple-path constraint: any shortest reachable counterexample visits pairwise
            // distinct states s_0..s_m, so its suffix s_{m-k}..s_m also has distinct states.
            induction_.assertDistinctFromPrevious(k);
        }

        const ir::Property& prop = search_.target().property();
        prover::GoalCheckResult step = induction_.checkGoal(
            induction_.encoder().encodePropertyViolation(k, prop), k, /*extractTrace=*/false);
        PropertyResult& res = search_.result();

        if (step.status == z3::unsat) {
            // Base holds for 0..k and P(0..k-1) /\ T(0..k-1) /\ A(0..k) [/\ simple-path] => P(k).
            // By strong induction, P holds for ALL cycles 0..infinity!
            res.status = CheckStatus::Proven;
            res.inductionK = k;
            searchLaterTrigger(k + 1);
            return true;
        }
        if (step.status == z3::unknown && SolverLimits::of(options_).any()) {
            res.status = CheckStatus::Unknown;
            res.detail = "inductive step at k=" + std::to_string(k) + ": " + step.unknownReason;
            return true;
        }
        // Extend induction hypothesis with P(k) for the next step k + 1.
        induction_.addConstraint(induction_.encoder().encodePropertyHolds(k, prop));
        return false;
    }

    /// The proof may close before the assertion has triggered. Searches the remaining cycles up
    /// to `depth`, so that a late trigger is not mistaken for a vacuous assertion.
    void searchLaterTrigger(uint32_t from) {
        if (!options_.checkVacuity)
            return;
        for (uint32_t t = from; t < options_.depth && !search_.trigger().triggered(); ++t) {
            base_.step(t, /*constrainInit=*/true);
            if (base_.checkConsistent() == z3::unsat)
                break;
            search_.trigger().check(base_, search_.target().property(), t);
        }
    }

    const CheckOptions& options_;
    prover::PropertySearch search_;
    UnrollingSession base_;
    UnrollingSession induction_;
};

} // namespace

void KInductionEngine::run(const ir::TransitionSystem& ts, const Targets& targets,
                           const CheckOptions& options, CheckReport& report) const {
    report.results.resize(targets.size());
    runParallel(targets.size(), options.jobs, [&](size_t i) {
        const ir::Property& prop = *targets[i];
        report.results[i] =
            prop.kind == ir::Property::Kind::Cover
                ? prover::searchProperty(ts, prop, options, report.assumeConflictCycle)
                : InductionProof(ts, prop, options).run();
    });
}

} // namespace formalrnm
