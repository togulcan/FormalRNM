// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "consistency.hpp"
#include "parallel.hpp"
#include "property_target.hpp"
#include "unrolling_session.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace formalrnm {

namespace {

/// Searches cycle `t`, which `session` has just unrolled, for a trigger. Stores what it found.
void searchTrigger(prover::UnrollingSession& session, const prover::PropertyTarget& target,
                   const CheckOptions& options, uint32_t t, PropertyVacuity& out) {
    const z3::expr trigger = session.encoder().encodePropertyTrigger(t, target.property());
    prover::GoalCheckResult found = session.checkGoal(trigger, t, /*extractTrace=*/true);
    if (found.status == z3::sat) {
        out.triggered = true;
        out.triggerUnknown = false;
        out.detail.clear();
        out.firstTriggerCycle = t;
        out.witness = target.lift(std::move(*found.trace), options.timeoutMs);
    } else if (found.status == z3::unknown) {
        out.triggerUnknown = true;
        out.detail = std::move(found.unknownReason);
    }
}

} // namespace

VacuityReport VacuityChecker::check(const CheckOptions& options) const {
    VacuityReport report;
    report.depth = options.depth;
    report.warnings = ts_.warnings;

    const Targets targets = selectAsserts(options);
    for (const auto* prop : targets)
        report.properties.push_back({.name = prop->name, .location = prop->location});
    if (options.depth == 0)
        return report;

    const ConsistencyChecker consistency(ts_);
    consistency.recordTransitionRelation(consistency.checkTransitionRelation(options), report);
    if (!report.transitionRelationConsistent) {
        for (auto& pv : report.properties) {
            pv.triggerUnknown = true;
            pv.detail = consistency.transitionConflictMessage(*report.trConflictCycle);
        }
        return report;
    }

    if (options.enableCoi)
        searchSeparately(targets, options, report);
    else
        searchShared(targets, options, report);
    return report;
}

VacuityChecker::Targets VacuityChecker::selectAsserts(const CheckOptions& options) const {
    if (!options.property)
        return ts_.asserts();
    Targets targets = ir::selectByPropertyName(ts_.asserts(), *options.property,
                                               [](const ir::Property* p) { return p->name; });
    if (targets.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");
    return targets;
}

void VacuityChecker::searchSeparately(const Targets& targets, const CheckOptions& options,
                                      VacuityReport& report) const {
    const auto assumptions = ConsistencyChecker(ts_).checkAssumptions(options);
    report.assumptionsConsistent = !assumptions.conflictCycle;
    report.assumeConflictCycle = assumptions.conflictCycle;

    const uint32_t maxDepth =
        std::min(options.depth, assumptions.conflictCycle.value_or(options.depth));
    runParallel(targets.size(), options.jobs, [&](size_t i) {
        PropertyVacuity& pv = report.properties[i];
        const prover::PropertyTarget target(ts_, *targets[i], /*enableCoi=*/true);
        prover::UnrollingSession session(target.ts(), prover::SolverLimits::of(options), "v");
        const uint32_t depth = session.effectiveDepth(maxDepth);
        for (uint32_t t = 0; t < depth && !pv.triggered; ++t) {
            session.step(t, /*constrainInit=*/true);
            searchTrigger(session, target, options, t, pv);
        }
    });
    for (const auto& pv : report.properties) {
        if (pv.witness && !pv.witness->warning.empty())
            report.warnings.push_back(pv.name + ": " + pv.witness->warning);
    }
}

void VacuityChecker::searchShared(const Targets& targets, const CheckOptions& options,
                                  VacuityReport& report) const {
    prover::UnrollingSession session(ts_, prover::SolverLimits::of(options), "v");
    const uint32_t depth = session.effectiveDepth(options.depth);
    // Keeps going after the last trigger, to detect later conflicts between the assumptions.
    for (uint32_t t = 0; t < depth; ++t) {
        session.step(t, /*constrainInit=*/true);
        if (session.checkConsistent() == z3::unsat) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = t;
            return;
        }
        for (size_t i = 0; i < targets.size(); ++i) {
            if (report.properties[i].triggered)
                continue;
            const prover::PropertyTarget target(ts_, *targets[i], /*enableCoi=*/false);
            searchTrigger(session, target, options, t, report.properties[i]);
        }
    }
}

} // namespace formalrnm
