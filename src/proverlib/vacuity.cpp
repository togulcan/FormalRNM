// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "coi.hpp"
#include "unrolling_session.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

VacuityChecker::VacuityChecker(const ir::TransitionSystem& ts) : ts_(ts) {}

std::optional<uint32_t> VacuityChecker::checkAssumptions(uint32_t depth, bool enableCoi,
                                                         uint32_t timeoutMs,
                                                         uint64_t rlimit) const {
    if (depth == 0 || ts_.assumes().empty())
        return std::nullopt;

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts_;
    if (enableCoi) {
        coi = CoiPruner(ts_).pruneForAssumes();
        workTs = &coi->pruned;
    }

    prover::UnrollingSession session(*workTs, timeoutMs, rlimit, "a");
    const uint32_t effectiveDepth = session.effectiveDepth(depth);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        session.step(t, /*constrainInit=*/true);
        if (session.checkConsistent() == z3::unsat)
            return t;
    }
    return std::nullopt;
}

VacuityReport VacuityChecker::check(const CheckOptions& options) const {
    VacuityReport report;
    report.depth = options.depth;

    std::vector<const ir::Property*> targets;
    for (const auto* prop : ts_.asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    if (options.property && targets.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    if (options.depth == 0) {
        for (const auto* prop : targets)
            report.properties.push_back({.name = prop->name, .location = prop->location});
        return report;
    }

    // With COI enabled, check assumptions once and isolate each assertion's trigger
    // search to its own minimal cone-of-influence (parallelizable via `options.jobs`).
    if (options.enableCoi) {
        if (auto conflict = checkAssumptions(options.depth, /*enableCoi=*/true, options.timeoutMs,
                                             options.rlimit)) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = *conflict;
        }
        const uint32_t effectiveDepth = report.assumeConflictCycle
                                            ? std::min(options.depth, *report.assumeConflictCycle)
                                            : options.depth;

        report.properties.resize(targets.size());
        prover::UnrollingSession::runParallel(targets.size(), options.jobs, [&](size_t i) {
            const auto* origProp = targets[i];
            PropertyVacuity pv;
            pv.name = origProp->name;
            pv.location = origProp->location;

            prover::ScopedPropertyTarget target(ts_, *origProp, /*enableCoi=*/true);
            prover::UnrollingSession session(*target.ts, options.timeoutMs, options.rlimit, "v");
            const uint32_t propDepth = session.effectiveDepth(effectiveDepth);

            for (uint32_t t = 0; t < propDepth; ++t) {
                session.step(t, /*constrainInit=*/true);
                z3::expr trig = session.encoder().encodePropertyTrigger(t, *target.prop);
                prover::GoalCheckResult chk = session.checkGoal(trig, t, /*extractTrace=*/true);
                if (chk.status == z3::sat) {
                    pv.triggered = true;
                    pv.firstTriggerCycle = t;
                    pv.witness = target.maybeLift(std::move(*chk.trace), ts_);
                    break;
                }
                if (chk.status == z3::unknown)
                    break;
            }
            report.properties[i] = std::move(pv);
        });
        return report;
    }

    // Non-COI path: shared incremental trigger sweep over the full TransitionSystem.
    report.properties.resize(targets.size());
    std::vector<size_t> pending;
    pending.reserve(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        report.properties[i].name = targets[i]->name;
        report.properties[i].location = targets[i]->location;
        pending.push_back(i);
    }

    prover::UnrollingSession session(ts_, options.timeoutMs, options.rlimit, "v");
    const uint32_t effectiveDepth = session.effectiveDepth(options.depth);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        session.step(t, /*constrainInit=*/true);

        if (session.checkConsistent() == z3::unsat) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = t;
            break;
        }

        if (pending.empty())
            continue; // keep stepping to detect delayed assumption conflicts

        std::vector<size_t> stillPending;
        stillPending.reserve(pending.size());
        for (size_t idx : pending) {
            z3::expr trig = session.encoder().encodePropertyTrigger(t, *targets[idx]);
            prover::GoalCheckResult chk = session.checkGoal(trig, t, /*extractTrace=*/true);
            if (chk.status == z3::sat) {
                report.properties[idx].triggered = true;
                report.properties[idx].firstTriggerCycle = t;
                report.properties[idx].witness = std::move(chk.trace);
            } else if (chk.status != z3::unknown) {
                stillPending.push_back(idx);
            }
        }
        pending = std::move(stillPending);
    }

    return report;
}

} // namespace formalrnm
