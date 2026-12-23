// SPDX-License-Identifier: MIT
#include "bmc_engine.hpp"

#include "unrolling_session.hpp"
#include "vacuity.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

namespace {

struct PropertyCheckState {
    PropertyResult result;
    bool triggered = false;
    bool triggerUnknown = false;
    std::string triggerUnknownReason;
    bool decided = false;
};

PropertyCheckState makeInitialState(const ir::Property& prop) {
    PropertyCheckState st;
    st.result.kind = prop.kind;
    st.result.name = prop.name;
    st.result.location = prop.location;
    st.result.status = (prop.kind == ir::Property::Kind::Cover) ? CheckStatus::Unreachable
                                                                : CheckStatus::Pass;
    return st;
}

void stepPropertyAtCycle(prover::UnrollingSession& session, uint32_t t, const ir::Property& prop,
                         const CheckOptions& options, PropertyCheckState& st,
                         const ir::TransitionSystem* origTs,
                         const prover::ScopedPropertyTarget* target) {
    if (prop.kind == ir::Property::Kind::Cover) {
        z3::expr hit = session.encoder().encodeCoverHit(t, prop);
        prover::GoalCheckResult chk = session.checkGoal(hit, t, /*extractTrace=*/true);
        if (chk.status == z3::sat) {
            st.result.status = CheckStatus::Covered;
            st.result.cex = (target && origTs)
                                ? target->maybeLift(std::move(*chk.trace), *origTs, options.timeoutMs)
                                : std::move(*chk.trace);
            st.decided = true;
        } else if (chk.status == z3::unknown) {
            st.result.status = CheckStatus::Unknown;
            st.result.detail = std::move(chk.unknownReason);
            st.decided = true;
        }
        return;
    }

    z3::expr viol = session.encoder().encodePropertyViolation(t, prop);
    prover::GoalCheckResult chk = session.checkGoal(viol, t, /*extractTrace=*/true);
    if (chk.status == z3::sat) {
        st.result.status = CheckStatus::Fail;
        st.result.cex = (target && origTs) ? target->maybeLift(std::move(*chk.trace), *origTs, options.timeoutMs)
                                           : std::move(*chk.trace);
        st.triggered = true;
        st.decided = true;
    } else if (chk.status == z3::unknown) {
        st.result.status = CheckStatus::Unknown;
        st.result.detail = std::move(chk.unknownReason);
        st.decided = true;
    }

    if (chk.status == z3::unsat && options.checkVacuity && !st.triggered) {
        z3::expr trig = session.encoder().encodePropertyTrigger(t, prop);
        prover::GoalCheckResult trigChk = session.checkGoal(trig, t, /*extractTrace=*/false);
        if (trigChk.status == z3::sat) {
            st.triggered = true;
            st.triggerUnknown = false;
        } else if (trigChk.status == z3::unknown) {
            st.triggerUnknown = true;
            st.triggerUnknownReason = std::move(trigChk.unknownReason);
        }
    }
}

void finalizePropertyState(PropertyCheckState& st, const CheckOptions& options,
                           std::optional<uint32_t> assumeConflictCycle) {
    auto& res = st.result;
    if (res.isCover() && res.status == CheckStatus::Unreachable) {
        res.detail = "not reached within depth " + std::to_string(options.depth);
    } else if (options.checkVacuity && !res.isCover() && res.status == CheckStatus::Pass &&
               !st.triggered) {
        if (st.triggerUnknown) {
            res.vacuityUnknown = true;
            res.detail = "vacuity trigger check returned unknown" +
                         (st.triggerUnknownReason.empty() ? ""
                                                          : " (" + st.triggerUnknownReason + ")");
        } else {
            res.vacuous = true;
            if (assumeConflictCycle) {
                res.detail = "precondition never triggered before assumptions became unsatisfiable "
                             "at cycle " +
                             std::to_string(*assumeConflictCycle);
            } else {
                res.detail = "precondition never triggered within depth " +
                             std::to_string(options.depth);
            }
        }
    }
}

PropertyResult checkSinglePropertyCoi(const ir::TransitionSystem& origTs,
                                      const ir::Property& origProp, const CheckOptions& options,
                                      std::optional<uint32_t> assumeConflictCycle) {
    if (origProp.kind == ir::Property::Kind::Cover) {
        return prover::UnrollingSession::checkCoverProperty(origTs, origProp, options,
                                                            assumeConflictCycle);
    }

    PropertyCheckState st = makeInitialState(origProp);
    if (options.depth == 0)
        return std::move(st.result);

    prover::ScopedPropertyTarget target(origTs, origProp, /*enableCoi=*/true);
    prover::UnrollingSession session(*target.ts, options.timeoutMs, options.rlimit, "b");

    uint32_t maxCycles =
        assumeConflictCycle ? std::min(options.depth, *assumeConflictCycle) : options.depth;
    maxCycles = session.effectiveDepth(maxCycles);

    for (uint32_t t = 0; t < maxCycles && !st.decided; ++t) {
        session.step(t, /*constrainInit=*/true);
        stepPropertyAtCycle(session, t, *target.prop, options, st, &origTs, &target);
    }

    finalizePropertyState(st, options, assumeConflictCycle);
    return std::move(st.result);
}

} // namespace

CheckReport BmcEngine::check(const ir::TransitionSystem& ts, const CheckOptions& options) const {
    CheckReport report;
    report.depth = options.depth;
    report.engine = Engine::Bmc;
    report.strictVacuity = options.strictVacuity;
    report.warnings = ts.warnings;

    std::vector<const ir::Property*> targets;
    for (const auto* prop : ts.checkables()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    if (options.property && targets.empty())
        throw std::runtime_error("property not found: '" + *options.property + "'");

    if (options.depth > 0) {
        std::string trInconclusive;
        const auto trConflict = VacuityChecker(ts).checkTransitionRelation(
            options.depth, options.timeoutMs, options.rlimit, &trInconclusive);
        if (!trInconclusive.empty())
            report.warnings.push_back(trInconclusive);
        if (trConflict) {
            report.transitionRelationConsistent = false;
            report.trConflictCycle = *trConflict;
            std::string msg = "transition relation is unsatisfiable at cycle " +
                              std::to_string(*trConflict) +
                              " (e.g. combinational loop or contradictory signal definitions)";
            report.warnings.push_back(msg);
            report.results.reserve(targets.size());
            for (const auto* prop : targets) {
                report.results.push_back({
                    .kind = prop->kind,
                    .name = prop->name,
                    .location = prop->location,
                    .status = CheckStatus::Unknown,
                    .detail = msg,
                });
            }
            return report;
        }
    }

    if (targets.empty()) {
        if (options.checkVacuity && options.depth > 0 && !ts.assumes().empty()) {
            if (auto conflict = VacuityChecker(ts).checkAssumptions(
                    options.depth, options.enableCoi, options.timeoutMs, options.rlimit)) {
                report.assumptionsConsistent = false;
                report.assumeConflictCycle = *conflict;
                report.warnings.push_back(
                    "assumptions become unsatisfiable at cycle " + std::to_string(*conflict) +
                    " (assertions from this cycle onward pass vacuously)");
            }
        }
        return report;
    }

    // With COI enabled, isolate each property into its own minimal cone-of-influence
    // solver (and run independent properties in parallel when `options.jobs != 1`).
    if (options.enableCoi) {
        if (options.checkVacuity && options.depth > 0 && !ts.assumes().empty()) {
            if (auto conflict = VacuityChecker(ts).checkAssumptions(
                    options.depth, true, options.timeoutMs, options.rlimit)) {
                report.assumptionsConsistent = false;
                report.assumeConflictCycle = *conflict;
                report.warnings.push_back(
                    "assumptions become unsatisfiable at cycle " + std::to_string(*conflict) +
                    " (assertions from this cycle onward pass vacuously)");
            }
        }

        report.results.resize(targets.size());
        prover::UnrollingSession::runParallel(targets.size(), options.jobs, [&](size_t i) {
            report.results[i] =
                checkSinglePropertyCoi(ts, *targets[i], options, report.assumeConflictCycle);
        });

        // Collect warnings in deterministic property order.
        for (const auto& res : report.results)
            prover::appendResultWarnings(res, report.warnings);
        return report;
    }

    // Non-COI path: shared incremental BMC unrolling over the full TransitionSystem.
    std::vector<PropertyCheckState> states;
    states.reserve(targets.size());
    std::vector<size_t> active;
    active.reserve(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        states.push_back(makeInitialState(*targets[i]));
        active.push_back(i);
    }

    if (options.depth == 0) {
        for (auto& st : states)
            report.results.push_back(std::move(st.result));
        return report;
    }

    prover::UnrollingSession session(ts, options.timeoutMs, options.rlimit, "b");
    uint32_t effectiveDepth = session.effectiveDepth(options.depth);

    // The shared session skips idle cycles in event-driven systems, so there it cannot tell a
    // conflict between assumptions from inputs that have simply stopped changing.
    const bool checkConflictInline = options.checkVacuity && !ts.eventDriven;
    if (options.checkVacuity && ts.eventDriven) {
        if (auto conflict = VacuityChecker(ts).checkAssumptions(
                options.depth, /*enableCoi=*/false, options.timeoutMs, options.rlimit)) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = *conflict;
            report.warnings.push_back(
                "assumptions become unsatisfiable at cycle " + std::to_string(*conflict) +
                " (assertions from this cycle onward pass vacuously)");
            effectiveDepth = std::min(effectiveDepth, *conflict);
        }
    }

    for (uint32_t t = 0; t < effectiveDepth && (!active.empty() || checkConflictInline); ++t) {
        session.step(t, /*constrainInit=*/true);

        if (checkConflictInline && report.assumptionsConsistent) {
            if (session.checkConsistent() == z3::unsat) {
                report.assumptionsConsistent = false;
                report.assumeConflictCycle = t;
                report.warnings.push_back(
                    "assumptions become unsatisfiable at cycle " + std::to_string(t) +
                    " (assertions from this cycle onward pass vacuously)");
                break;
            }
        }

        if (active.empty())
            continue;

        std::vector<size_t> stillActive;
        stillActive.reserve(active.size());

        for (size_t idx : active) {
            stepPropertyAtCycle(session, t, *targets[idx], options, states[idx], /*origTs=*/nullptr,
                                /*target=*/nullptr);
            if (!states[idx].decided)
                stillActive.push_back(idx);
        }

        active = std::move(stillActive);
    }

    report.results.reserve(targets.size());
    for (auto& st : states) {
        finalizePropertyState(st, options, report.assumeConflictCycle);
        prover::appendResultWarnings(st.result, report.warnings);
        report.results.push_back(std::move(st.result));
    }

    return report;
}

} // namespace formalrnm
