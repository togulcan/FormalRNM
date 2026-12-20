// SPDX-License-Identifier: MIT
#include "bmc_engine.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "vacuity.hpp"
#include "z3_encoder.hpp"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

namespace {

PropertyResult checkSinglePropertyCoi(const ir::TransitionSystem& origTs,
                                      const ir::Property& origProp, const BmcOptions& options,
                                      std::optional<uint32_t> assumeConflictCycle) {
    PropertyResult res;
    res.kind = origProp.kind;
    res.name = origProp.name;
    res.location = origProp.location;
    res.status = (origProp.kind == ir::Property::Kind::Cover) ? CheckStatus::Unreachable
                                                              : CheckStatus::Pass;

    if (options.depth == 0)
        return res;

    CoiResult coi = CoiPruner(origTs).prune({origProp.name});
    const ir::Property* workProp = nullptr;
    for (const auto* p : coi.pruned.checkables()) {
        if (p->name == origProp.name) {
            workProp = p;
            break;
        }
    }
    if (!workProp)
        throw std::logic_error("COI pruning dropped target property: " + origProp.name);

    uint32_t effectiveDepth =
        assumeConflictCycle ? std::min(options.depth, *assumeConflictCycle) : options.depth;

    // A purely combinational COI (no State signals) repeats an identical, independent
    // copy of cycle 0 at every t >= 1, so cycle 0 is exact for all depths >= 1.
    bool hasState = false;
    for (const auto& sig : coi.pruned.signals) {
        if (sig.kind == ir::SignalKind::State) {
            hasState = true;
            break;
        }
    }
    if (!hasState && effectiveDepth > 1)
        effectiveDepth = 1;

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(coi.pruned, ctx);
    prover::CounterexampleExtractor extractor(encoder);

    bool triggered = false;
    bool decided = false;

    for (uint32_t t = 0; t < effectiveDepth && !decided; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);

        if (workProp->kind == ir::Property::Kind::Cover) {
            z3::expr hit = encoder.encodeCoverHit(t, *workProp);
            encoder.flushAux(solver);

            solver.push();
            solver.add(hit);
            z3::check_result chk = solver.check();
            if (chk == z3::sat) {
                Counterexample rawWitness = extractor.extract(solver.get_model(), t);
                res.status = CheckStatus::Covered;
                res.cex = prover::CounterexampleExtractor::lift(rawWitness, origTs, coi);
                decided = true;
            } else if (chk == z3::unknown) {
                res.status = CheckStatus::Unknown;
                res.detail = solver.reason_unknown();
                decided = true;
            }
            solver.pop();
            continue;
        }

        z3::expr viol = encoder.encodePropertyViolation(t, *workProp);
        encoder.flushAux(solver);

        solver.push();
        solver.add(viol);
        z3::check_result chk = solver.check();
        if (chk == z3::sat) {
            Counterexample rawCex = extractor.extract(solver.get_model(), t);
            res.status = CheckStatus::Fail;
            res.cex = prover::CounterexampleExtractor::lift(rawCex, origTs, coi);
            triggered = true;
            decided = true;
        } else if (chk == z3::unknown) {
            res.status = CheckStatus::Unknown;
            res.detail = solver.reason_unknown();
            decided = true;
        }
        solver.pop();

        if (chk == z3::unsat && options.checkVacuity && !triggered) {
            z3::expr trig = encoder.encodePropertyTrigger(t, *workProp);
            encoder.flushAux(solver);
            solver.push();
            solver.add(trig);
            if (solver.check() == z3::sat)
                triggered = true;
            solver.pop();
        }
    }

    if (res.isCover() && res.status == CheckStatus::Unreachable) {
        res.detail = "not reached within depth " + std::to_string(options.depth);
    } else if (options.checkVacuity && !res.isCover() && res.status == CheckStatus::Pass &&
               !triggered) {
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

BmcReport BmcEngine::check(const ir::TransitionSystem& ts, const BmcOptions& options) const {
    BmcReport report;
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
            if (auto conflict = VacuityChecker(ts).checkAssumptions(options.depth, options.enableCoi)) {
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
    // solver (matching KInductionEngine) so unrelated subsystems and auxiliary BV/LIA
    // axioms never pollute one another across properties.
    if (options.enableCoi) {
        if (options.checkVacuity && options.depth > 0 && !ts.assumes().empty()) {
            if (auto conflict = VacuityChecker(ts).checkAssumptions(options.depth, true)) {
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
                checkSinglePropertyCoi(ts, *prop, options, report.assumeConflictCycle);
            if (!res.isCover() && res.vacuous)
                report.warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
            report.results.push_back(std::move(res));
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

    bool hasState = false;
    for (const auto& sig : ts.signals) {
        if (sig.kind == ir::SignalKind::State) {
            hasState = true;
            break;
        }
    }
    const uint32_t effectiveDepth = hasState ? options.depth : std::min(options.depth, 1u);

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(ts, ctx);
    prover::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < effectiveDepth && (!active.empty() || options.checkVacuity); ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);

        if (options.checkVacuity && report.assumptionsConsistent) {
            if (solver.check() == z3::unsat) {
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
            if (prop->kind == ir::Property::Kind::Cover) {
                z3::expr hit = encoder.encodeCoverHit(t, *prop);
                encoder.flushAux(solver);

                solver.push();
                solver.add(hit);

                z3::check_result res = solver.check();
                if (res == z3::sat) {
                    report.results[idx].status = CheckStatus::Covered;
                    report.results[idx].cex = extractor.extract(solver.get_model(), t);
                } else if (res == z3::unknown) {
                    report.results[idx].status = CheckStatus::Unknown;
                    report.results[idx].detail = solver.reason_unknown();
                } else {
                    stillActive.push_back(idx);
                }

                solver.pop();
                continue;
            }

            z3::expr viol = encoder.encodePropertyViolation(t, *prop);
            encoder.flushAux(solver);

            solver.push();
            solver.add(viol);

            z3::check_result res = solver.check();
            if (res == z3::sat) {
                report.results[idx].status = CheckStatus::Fail;
                report.results[idx].cex = extractor.extract(solver.get_model(), t);
                triggered[idx] = true;
            } else if (res == z3::unknown) {
                report.results[idx].status = CheckStatus::Unknown;
                report.results[idx].detail = solver.reason_unknown();
            } else {
                stillActive.push_back(idx);
            }

            solver.pop();

            if (res == z3::unsat && options.checkVacuity && !triggered[idx]) {
                z3::expr trig = encoder.encodePropertyTrigger(t, *prop);
                encoder.flushAux(solver);
                solver.push();
                solver.add(trig);
                if (solver.check() == z3::sat)
                    triggered[idx] = true;
                solver.pop();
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
