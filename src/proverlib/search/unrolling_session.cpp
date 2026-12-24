// SPDX-License-Identifier: MIT
#include "unrolling_session.hpp"

#include <utility>

namespace formalrnm::prover {

UnrollingSession::UnrollingSession(const ir::TransitionSystem& ts, const SolverLimits& limits,
                                   std::string symPrefix) :
    ts_(ts),
    solver_(ctx_, z3::solver::simple{}),
    encoder_(ts_, ctx_, std::move(symPrefix)),
    extractor_(encoder_),
    skipIdleCycles_(ts.eventDriven) {
    limits.applyTo(solver_);
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        if (ts_.signals[id].kind == ir::SignalKind::State)
            stateIds_.push_back(id);
    }
}

void UnrollingSession::step(uint32_t t, bool constrainInit, bool includeAssumes) {
    encoder_.assertCycleConstraints(solver_, t, constrainInit, includeAssumes);
    if (!skipIdleCycles_ || t == 0)
        return;
    // Dropping the idle cycles of any trace leaves a trace that reaches the same states, so
    // requiring an input change loses no violation or cover, and bounds count useful cycles only.
    z3::expr_vector changes(ctx_);
    for (ir::SignalId id = 0; id < ts_.signals.size(); ++id) {
        if (ts_.signals[id].kind == ir::SignalKind::Input)
            changes.push_back(encoder_.sigVar(t - 1, id) != encoder_.sigVar(t, id));
    }
    if (!changes.empty())
        solver_.add(z3::mk_or(changes));
}

z3::check_result UnrollingSession::checkConsistent() {
    return solver_.check();
}

GoalCheckResult UnrollingSession::checkGoal(const z3::expr& goal, uint32_t t, bool extractTrace) {
    encoder_.flushAux(solver_);
    GoalCheckResult out;
    solver_.push();
    solver_.add(goal);
    out.status = solver_.check();
    if (out.status == z3::sat && extractTrace) {
        out.trace = extractor_.extract(solver_.get_model(), t);
    } else if (out.status == z3::unknown) {
        out.unknownReason = solver_.reason_unknown();
    }
    solver_.pop();
    return out;
}

void UnrollingSession::addConstraint(const z3::expr& constraint) {
    encoder_.flushAux(solver_);
    solver_.add(constraint);
}

void UnrollingSession::assertDistinctFromPrevious(uint32_t k) {
    if (stateIds_.empty() || k == 0)
        return;
    for (uint32_t j = 0; j < k; ++j) {
        z3::expr_vector diffs(ctx_);
        for (ir::SignalId id : stateIds_)
            diffs.push_back(encoder_.sigVar(j, id) != encoder_.sigVar(k, id));
        solver_.add(z3::mk_or(diffs));
    }
}

uint32_t UnrollingSession::effectiveDepth(uint32_t requestedDepth) const {
    if (hasState() || requestedDepth <= 1)
        return requestedDepth;
    // A stateless system repeats an identical independent copy of cycle 0 every tick.
    return 1;
}

} // namespace formalrnm::prover
