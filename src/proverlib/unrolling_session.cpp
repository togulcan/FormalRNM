// SPDX-License-Identifier: MIT
#include "unrolling_session.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace formalrnm::prover {

UnrollingSession::UnrollingSession(const ir::TransitionSystem& ts, uint32_t timeoutMs,
                                   uint64_t rlimit, std::string symPrefix) :
    ts_(ts),
    solver_(ctx_, z3::solver::simple{}),
    encoder_(ts_, ctx_, std::move(symPrefix)),
    extractor_(encoder_),
    skipIdleCycles_(ts.eventDriven) {
    if (timeoutMs > 0 || rlimit > 0) {
        z3::params p(ctx_);
        if (timeoutMs > 0)
            p.set("timeout", static_cast<unsigned>(timeoutMs));
        if (rlimit > 0) {
            const uint64_t capped =
                std::min<uint64_t>(rlimit, std::numeric_limits<unsigned>::max());
            p.set("rlimit", static_cast<unsigned>(capped));
        }
        solver_.set(p);
    }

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

uint32_t UnrollingSession::resolveWorkerCount(uint32_t jobs, size_t taskCount) {
    if (taskCount <= 1)
        return 1;
    uint32_t requested = jobs;
    if (requested == 0) {
        requested = std::thread::hardware_concurrency();
        if (requested == 0)
            requested = 1;
    }
    return static_cast<uint32_t>(std::min<size_t>(requested, taskCount));
}

ScopedPropertyTarget::ScopedPropertyTarget(const ir::TransitionSystem& origTs,
                                           const ir::Property& origProp, bool enableCoi) :
    ts(&origTs), prop(&origProp) {
    if (!enableCoi)
        return;
    coi = CoiPruner(origTs).prune({origProp.name});
    ts = &coi->pruned;
    prop = nullptr;
    for (const auto* p : ts->checkables()) {
        if (p->name == origProp.name && p->kind == origProp.kind) {
            prop = p;
            break;
        }
    }
    if (!prop)
        throw std::logic_error("COI pruning dropped target property: " + origProp.name);
}

Counterexample ScopedPropertyTarget::maybeLift(Counterexample raw,
                                               const ir::TransitionSystem& origTs,
                                               uint32_t timeoutMs) const {
    if (!coi)
        return raw;
    return CounterexampleExtractor::lift(raw, origTs, *coi, nullptr, timeoutMs);
}

PropertyResult UnrollingSession::checkCoverProperty(const ir::TransitionSystem& origTs,
                                                    const ir::Property& origProp,
                                                    const CheckOptions& options,
                                                    std::optional<uint32_t> assumeConflictCycle) {
    PropertyResult res;
    res.kind = ir::Property::Kind::Cover;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = CheckStatus::Unreachable;

    if (options.depth == 0)
        return res;

    ScopedPropertyTarget target(origTs, origProp, options.enableCoi);
    UnrollingSession session(*target.ts, options.timeoutMs, options.rlimit, "c");

    uint32_t maxCycles =
        assumeConflictCycle ? std::min(options.depth, *assumeConflictCycle) : options.depth;
    maxCycles = session.effectiveDepth(maxCycles);

    for (uint32_t t = 0; t < maxCycles; ++t) {
        session.step(t, /*constrainInit=*/true);
        z3::expr hit = session.encoder().encodeCoverHit(t, *target.prop);
        GoalCheckResult chk = session.checkGoal(hit, t, /*extractTrace=*/true);
        if (chk.status == z3::sat) {
            res.status = CheckStatus::Covered;
            res.cex = target.maybeLift(std::move(*chk.trace), origTs, options.timeoutMs);
            return res;
        }
        if (chk.status == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = std::move(chk.unknownReason);
            return res;
        }
    }

    res.detail = "not reached within depth " + std::to_string(options.depth);
    return res;
}

void appendResultWarnings(const PropertyResult& res, std::vector<std::string>& warnings) {
    if (!res.isCover() && res.vacuous) {
        warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
    } else if (!res.isCover() && res.vacuityUnknown) {
        warnings.push_back("vacuity check for property '" + res.name +
                           "' is inconclusive: " + res.detail);
    }
    if (res.cex && !res.cex->warning.empty())
        warnings.push_back(res.name + ": " + res.cex->warning);
}

} // namespace formalrnm::prover
