// SPDX-License-Identifier: MIT
#include "kinduction_engine.hpp"

#include "unrolling_session.hpp"
#include "vacuity.hpp"

#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

PropertyResult KInductionEngine::proveSingleProperty(const ir::TransitionSystem& origTs,
                                                     const ir::Property& origProp,
                                                     const CheckOptions& options) {
    PropertyResult res;
    res.kind = ir::Property::Kind::Assert;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = CheckStatus::Pass;

    if (options.depth == 0)
        return res;

    prover::ScopedPropertyTarget target(origTs, origProp, options.enableCoi);
    prover::UnrollingSession baseSession(*target.ts, options.timeoutMs, options.rlimit, "b");
    prover::UnrollingSession indSession(*target.ts, options.timeoutMs, options.rlimit, "i");

    bool triggered = false;
    bool triggerUnknown = false;
    std::string triggerUnknownReason;

    auto checkTriggerAt = [&](uint32_t t) {
        z3::expr trig = baseSession.encoder().encodePropertyTrigger(t, *target.prop);
        prover::GoalCheckResult chk = baseSession.checkGoal(trig, t, /*extractTrace=*/false);
        if (chk.status == z3::sat) {
            triggered = true;
            triggerUnknown = false;
        } else if (chk.status == z3::unknown) {
            triggerUnknown = true;
            triggerUnknownReason = std::move(chk.unknownReason);
        }
    };

    auto recordUntriggeredVacuity = [&](bool appendToDetail) {
        if (triggerUnknown) {
            res.vacuityUnknown = true;
            std::string msg = "vacuity trigger check returned unknown" +
                              (triggerUnknownReason.empty()
                                   ? ""
                                   : " (" + triggerUnknownReason + ")");
            if (appendToDetail && !res.detail.empty())
                res.detail += "; " + msg;
            else
                res.detail = msg;
        } else {
            res.vacuous = true;
            std::string msg =
                "precondition never triggered within depth " + std::to_string(options.depth);
            if (appendToDetail && !res.detail.empty())
                res.detail += "; " + msg;
            else
                res.detail = msg;
        }
    };

    const bool hasResourceLimit = (options.timeoutMs > 0 || options.rlimit > 0);

    for (uint32_t k = 0; k < options.depth; ++k) {
        // --- 1. Base case at cycle k (constrained by initial state I(s_0)) ---
        baseSession.step(k, /*constrainInit=*/true);
        z3::expr baseViol = baseSession.encoder().encodePropertyViolation(k, *target.prop);
        prover::GoalCheckResult baseChk = baseSession.checkGoal(baseViol, k, /*extractTrace=*/true);
        if (baseChk.status == z3::sat) {
            res.status = CheckStatus::Fail;
            res.cex = target.maybeLift(std::move(*baseChk.trace), origTs);
            return res;
        }
        if (baseChk.status == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = std::move(baseChk.unknownReason);
            return res;
        }

        if (options.checkVacuity && !triggered)
            checkTriggerAt(k);

        // --- 2. Inductive step at depth k (unconstrained arbitrary start s_0) ---
        indSession.step(k, /*constrainInit=*/false);
        if (options.simplePath && k > 0 && indSession.hasState()) {
            // Simple-path constraint: any shortest reachable counterexample visits pairwise
            // distinct states s_0..s_m, so its suffix s_{m-k}..s_m also has distinct states.
            indSession.assertDistinctFromPrevious(k);
        }

        z3::expr indViol = indSession.encoder().encodePropertyViolation(k, *target.prop);
        prover::GoalCheckResult indChk = indSession.checkGoal(indViol, k, /*extractTrace=*/false);

        if (indChk.status == z3::unsat) {
            // Base holds for 0..k and P(0..k-1) /\ T(0..k-1) /\ A(0..k) [/\ simple-path] => P(k).
            // By strong induction, P holds for ALL cycles 0..infinity!
            res.status = CheckStatus::Proven;
            res.inductionK = k;

            // If trigger hasn't fired yet by cycle k, keep scanning baseSession up to
            // `depth - 1` so delayed triggers aren't falsely flagged vacuous.
            if (options.checkVacuity && !triggered) {
                for (uint32_t t = k + 1; t < options.depth && !triggered; ++t) {
                    baseSession.step(t, /*constrainInit=*/true);
                    if (baseSession.checkConsistent() == z3::unsat)
                        break;
                    checkTriggerAt(t);
                }
                if (!triggered)
                    recordUntriggeredVacuity(/*appendToDetail=*/false);
            }
            return res;
        }

        if (indChk.status == z3::unknown && hasResourceLimit) {
            res.status = CheckStatus::Unknown;
            res.detail =
                "inductive step at k=" + std::to_string(k) + ": " + indChk.unknownReason;
            return res;
        }

        // Extend induction hypothesis with P(k) for the next step k + 1.
        z3::expr indHold = indSession.encoder().encodePropertyHolds(k, *target.prop);
        indSession.addConstraint(indHold);
    }

    // No counterexample found within `depth`, but induction did not close.
    res.status = CheckStatus::Pass;
    res.detail = "bounded pass (k-induction inconclusive up to k=" +
                 std::to_string(options.depth - 1) + ")";
    if (options.checkVacuity && !triggered)
        recordUntriggeredVacuity(/*appendToDetail=*/true);
    return res;
}

CheckReport KInductionEngine::check(const ir::TransitionSystem& ts,
                                    const CheckOptions& options) const {
    CheckReport report;
    report.depth = options.depth;
    report.engine = Engine::KInduction;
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
        if (auto trConflict = VacuityChecker(ts).checkTransitionRelation(options.depth)) {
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

    report.results.resize(targets.size());
    prover::UnrollingSession::runParallel(targets.size(), options.jobs, [&](size_t i) {
        const auto* prop = targets[i];
        report.results[i] =
            (prop->kind == ir::Property::Kind::Cover)
                ? prover::UnrollingSession::checkCoverProperty(ts, *prop, options,
                                                               report.assumeConflictCycle)
                : proveSingleProperty(ts, *prop, options);
    });

    // Collect warnings in deterministic property order.
    for (const auto& res : report.results) {
        if (!res.isCover() && res.vacuous) {
            report.warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
        } else if (!res.isCover() && res.vacuityUnknown) {
            report.warnings.push_back("vacuity check for property '" + res.name +
                                      "' is inconclusive: " + res.detail);
        }
        if (res.cex && !res.cex->warning.empty())
            report.warnings.push_back(res.name + ": " + res.cex->warning);
    }

    return report;
}

} // namespace formalrnm
