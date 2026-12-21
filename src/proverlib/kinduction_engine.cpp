// SPDX-License-Identifier: MIT
#include "kinduction_engine.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "vacuity.hpp"
#include "z3_encoder.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

PropertyResult KInductionEngine::checkSingleCover(const ir::TransitionSystem& origTs,
                                                  const ir::Property& origProp,
                                                  const BmcOptions& options,
                                                  std::vector<std::string>& warnings) {
    PropertyResult res;
    res.kind = ir::Property::Kind::Cover;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = CheckStatus::Unreachable;

    if (options.depth == 0)
        return res;

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &origTs;
    const ir::Property* workProp = &origProp;

    if (options.enableCoi) {
        coi = CoiPruner(origTs).prune({origProp.name});
        workTs = &coi->pruned;
        workProp = nullptr;
        for (const auto* p : workTs->covers()) {
            if (p->name == origProp.name) {
                workProp = p;
                break;
            }
        }
        if (!workProp)
            throw std::logic_error("COI pruning dropped target cover: " + origProp.name);
    }

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder enc(*workTs, ctx, "c");
    prover::CounterexampleExtractor extractor(enc);

    for (uint32_t t = 0; t < options.depth; ++t) {
        enc.assertCycleConstraints(solver, t, /*constrainInit=*/true);
        z3::expr hit = enc.encodeCoverHit(t, *workProp);
        enc.flushAux(solver);

        solver.push();
        solver.add(hit);
        z3::check_result chk = solver.check();
        if (chk == z3::sat) {
            Counterexample rawWitness = extractor.extract(solver.get_model(), t);
            res.status = CheckStatus::Covered;
            res.cex = coi ? prover::CounterexampleExtractor::lift(rawWitness, origTs, *coi,
                                                                  &warnings)
                          : std::move(rawWitness);
            solver.pop();
            return res;
        }
        if (chk == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = solver.reason_unknown();
            solver.pop();
            return res;
        }
        solver.pop();
    }

    res.detail = "not reached within depth " + std::to_string(options.depth);
    return res;
}

PropertyResult KInductionEngine::proveSingleProperty(const ir::TransitionSystem& origTs,
                                                     const ir::Property& origProp,
                                                     const BmcOptions& options,
                                                     std::vector<std::string>& warnings) {
    PropertyResult res;
    res.kind = ir::Property::Kind::Assert;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = CheckStatus::Pass;

    if (options.depth == 0)
        return res;

    // Apply per-property Cone-of-Influence pruning when enabled.
    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &origTs;
    const ir::Property* workProp = &origProp;

    if (options.enableCoi) {
        coi = CoiPruner(origTs).prune({origProp.name});
        workTs = &coi->pruned;
        workProp = nullptr;
        for (const auto* p : workTs->asserts()) {
            if (p->name == origProp.name) {
                workProp = p;
                break;
            }
        }
        if (!workProp)
            throw std::logic_error("COI pruning dropped target assertion: " + origProp.name);
    }

    z3::context ctx;
    z3::solver baseSolver(ctx, z3::solver::simple{});
    z3::solver indSolver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder baseEnc(*workTs, ctx, "b");
    prover::Z3TsEncoder indEnc(*workTs, ctx, "i");
    prover::CounterexampleExtractor baseExtractor(baseEnc);

    bool triggered = false;
    bool triggerUnknown = false;
    std::string triggerUnknownReason;

    auto checkTriggerAt = [&](uint32_t t) {
        z3::expr trig = baseEnc.encodePropertyTrigger(t, *workProp);
        baseEnc.flushAux(baseSolver);
        baseSolver.push();
        baseSolver.add(trig);
        z3::check_result chk = baseSolver.check();
        if (chk == z3::sat) {
            triggered = true;
            triggerUnknown = false;
        } else if (chk == z3::unknown) {
            triggerUnknown = true;
            triggerUnknownReason = baseSolver.reason_unknown();
        }
        baseSolver.pop();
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
            warnings.push_back("vacuity check for property '" + res.name + "' is inconclusive: " +
                               msg);
        } else {
            res.vacuous = true;
            std::string msg =
                "precondition never triggered within depth " + std::to_string(options.depth);
            if (appendToDetail && !res.detail.empty())
                res.detail += "; " + msg;
            else
                res.detail = msg;
            warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
        }
    };

    for (uint32_t k = 0; k < options.depth; ++k) {
        // --- 1. Base case at cycle k (constrained by initial state I(s_0)) ---
        baseEnc.assertCycleConstraints(baseSolver, k, /*constrainInit=*/true);
        z3::expr baseViol = baseEnc.encodePropertyViolation(k, *workProp);
        baseEnc.flushAux(baseSolver);

        baseSolver.push();
        baseSolver.add(baseViol);
        z3::check_result baseRes = baseSolver.check();
        if (baseRes == z3::sat) {
            Counterexample rawCex = baseExtractor.extract(baseSolver.get_model(), k);
            res.status = CheckStatus::Fail;
            res.cex = coi ? prover::CounterexampleExtractor::lift(rawCex, origTs, *coi, &warnings)
                          : std::move(rawCex);
            baseSolver.pop();
            return res;
        }
        if (baseRes == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = baseSolver.reason_unknown();
            baseSolver.pop();
            return res;
        }
        baseSolver.pop();

        if (options.checkVacuity && !triggered)
            checkTriggerAt(k);

        // --- 2. Inductive step at depth k (unconstrained arbitrary start s_0) ---
        indEnc.assertCycleConstraints(indSolver, k, /*constrainInit=*/false);
        z3::expr indViol = indEnc.encodePropertyViolation(k, *workProp);
        indEnc.flushAux(indSolver);

        indSolver.push();
        indSolver.add(indViol);
        z3::check_result indRes = indSolver.check();
        indSolver.pop();

        if (indRes == z3::unsat) {
            // Base holds for 0..k and P(0..k-1) /\ T(0..k-1) /\ A(0..k) => P(k).
            // By strong induction, P holds for ALL cycles 0..infinity!
            res.status = CheckStatus::Proven;
            res.inductionK = k;

            // If trigger hasn't fired yet by cycle k, keep scanning baseSolver up to
            // `depth - 1` so delayed triggers aren't falsely flagged vacuous.
            if (options.checkVacuity && !triggered) {
                for (uint32_t t = k + 1; t < options.depth && !triggered; ++t) {
                    baseEnc.assertCycleConstraints(baseSolver, t, /*constrainInit=*/true);
                    if (baseSolver.check() == z3::unsat)
                        break;
                    checkTriggerAt(t);
                }
                if (!triggered)
                    recordUntriggeredVacuity(/*appendToDetail=*/false);
            }
            return res;
        }

        // Extend induction hypothesis with P(k) for the next step k + 1.
        z3::expr indHold = indEnc.encodePropertyHolds(k, *workProp);
        indEnc.flushAux(indSolver);
        indSolver.add(indHold);
    }

    // No counterexample found within `depth`, but induction did not close.
    res.status = CheckStatus::Pass;
    res.detail = "bounded pass (k-induction inconclusive up to k=" +
                 std::to_string(options.depth - 1) + ")";
    if (options.checkVacuity && !triggered)
        recordUntriggeredVacuity(/*appendToDetail=*/true);
    return res;
}

BmcReport KInductionEngine::check(const ir::TransitionSystem& ts, const BmcOptions& options) const {
    BmcReport report;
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
        if (auto conflict =
                VacuityChecker(ts).checkAssumptions(options.depth, options.enableCoi)) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = *conflict;
            report.warnings.push_back(
                "assumptions become unsatisfiable at cycle " + std::to_string(*conflict) +
                " (assertions from this cycle onward pass vacuously)");
        }
    }

    report.results.reserve(targets.size());
    for (const auto* prop : targets) {
        PropertyResult res =
            (prop->kind == ir::Property::Kind::Cover)
                ? checkSingleCover(ts, *prop, options, report.warnings)
                : proveSingleProperty(ts, *prop, options, report.warnings);
        report.results.push_back(std::move(res));
    }

    return report;
}

} // namespace formalrnm
