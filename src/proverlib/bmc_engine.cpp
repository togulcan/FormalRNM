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

PropertyResult checkSinglePropertyCoi(const ir::TransitionSystem& origTs,
                                      const ir::Property& origProp, const CheckOptions& options,
                                      std::optional<uint32_t> assumeConflictCycle) {
    if (origProp.kind == ir::Property::Kind::Cover)
        return prover::UnrollingSession::checkCoverProperty(origTs, origProp, options,
                                                            assumeConflictCycle);

    PropertyResult res;
    res.kind = origProp.kind;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = CheckStatus::Pass;

    if (options.depth == 0)
        return res;

    prover::ScopedPropertyTarget target(origTs, origProp, /*enableCoi=*/true);
    prover::UnrollingSession session(*target.ts, options.timeoutMs, options.rlimit, "b");

    uint32_t maxCycles =
        assumeConflictCycle ? std::min(options.depth, *assumeConflictCycle) : options.depth;
    maxCycles = session.effectiveDepth(maxCycles);

    bool triggered = false;
    bool decided = false;

    for (uint32_t t = 0; t < maxCycles && !decided; ++t) {
        session.step(t, /*constrainInit=*/true);

        z3::expr viol = session.encoder().encodePropertyViolation(t, *target.prop);
        prover::GoalCheckResult chk = session.checkGoal(viol, t, /*extractTrace=*/true);
        if (chk.status == z3::sat) {
            res.status = CheckStatus::Fail;
            res.cex = target.maybeLift(std::move(*chk.trace), origTs);
            triggered = true;
            decided = true;
        } else if (chk.status == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = std::move(chk.unknownReason);
            decided = true;
        }

        if (chk.status == z3::unsat && options.checkVacuity && !triggered) {
            z3::expr trig = session.encoder().encodePropertyTrigger(t, *target.prop);
            if (session.checkGoal(trig, t, /*extractTrace=*/false).status == z3::sat)
                triggered = true;
        }
    }

    if (options.checkVacuity && res.status == CheckStatus::Pass && !triggered) {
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
    return res;
}

} // namespace

CheckReport BmcEngine::check(const ir::TransitionSystem& ts, const CheckOptions& options) const {
    CheckReport report;
    report.depth = options.depth;
    report.engine = Engine::Bmc;
    report.strictVacuity = options.strictVacuity;

    std::vector<const ir::Property*> targets;
    for (const auto* prop : ts.checkables()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    if (options.property && targets.empty())
        throw std::runtime_error("property not found: '" + *options.property + "'");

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
        for (const auto& res : report.results) {
            if (!res.isCover() && res.vacuous)
                report.warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
            if (res.cex && !res.cex->warning.empty())
                report.warnings.push_back(res.name + ": " + res.cex->warning);
        }
        return report;
    }

    // Non-COI path: shared incremental BMC unrolling over the full TransitionSystem.
    report.results.resize(targets.size());
    std::vector<size_t> active;
    active.reserve(targets.size());
    std::vector<bool> triggered(targets.size(), false);
    for (size_t i = 0; i < targets.size(); ++i) {
        report.results[i].kind = targets[i]->kind;
        report.results[i].name = targets[i]->name;
        report.results[i].location = targets[i]->location;
        report.results[i].status = (targets[i]->kind == ir::Property::Kind::Cover)
                                       ? CheckStatus::Unreachable
                                       : CheckStatus::Pass;
        active.push_back(i);
    }

    if (options.depth == 0)
        return report;

    prover::UnrollingSession session(ts, options.timeoutMs, options.rlimit, "b");
    const uint32_t effectiveDepth = session.effectiveDepth(options.depth);

    for (uint32_t t = 0; t < effectiveDepth && (!active.empty() || options.checkVacuity); ++t) {
        session.step(t, /*constrainInit=*/true);

        if (options.checkVacuity && report.assumptionsConsistent) {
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
            const auto* prop = targets[idx];
            const bool isCover = (prop->kind == ir::Property::Kind::Cover);
            z3::expr goal = isCover ? session.encoder().encodeCoverHit(t, *prop)
                                    : session.encoder().encodePropertyViolation(t, *prop);
            prover::GoalCheckResult chk = session.checkGoal(goal, t, /*extractTrace=*/true);

            if (chk.status == z3::sat) {
                report.results[idx].status = isCover ? CheckStatus::Covered : CheckStatus::Fail;
                report.results[idx].cex = std::move(chk.trace);
                if (!isCover)
                    triggered[idx] = true;
            } else if (chk.status == z3::unknown) {
                report.results[idx].status = CheckStatus::Unknown;
                report.results[idx].detail = std::move(chk.unknownReason);
            } else {
                stillActive.push_back(idx);
            }

            if (!isCover && chk.status == z3::unsat && options.checkVacuity && !triggered[idx]) {
                z3::expr trig = session.encoder().encodePropertyTrigger(t, *prop);
                if (session.checkGoal(trig, t, /*extractTrace=*/false).status == z3::sat)
                    triggered[idx] = true;
            }
        }

        active = std::move(stillActive);
    }

    for (size_t i = 0; i < targets.size(); ++i) {
        auto& r = report.results[i];
        if (r.isCover() && r.status == CheckStatus::Unreachable) {
            r.detail = "not reached within depth " + std::to_string(options.depth);
        } else if (options.checkVacuity && !r.isCover() && r.status == CheckStatus::Pass &&
                   !triggered[i]) {
            r.vacuous = true;
            if (!report.assumptionsConsistent && report.assumeConflictCycle) {
                r.detail = "precondition never triggered before assumptions became unsatisfiable "
                           "at cycle " +
                           std::to_string(*report.assumeConflictCycle);
            } else {
                r.detail = "precondition never triggered within depth " +
                           std::to_string(options.depth);
            }
            report.warnings.push_back("property '" + r.name + "' is vacuous: " + r.detail);
        }
    }

    return report;
}

} // namespace formalrnm
