// SPDX-License-Identifier: MIT
#include "bmc_engine.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "vacuity.hpp"
#include "z3_encoder.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

BmcReport BmcEngine::check(const ir::TransitionSystem& ts, const BmcOptions& options) const {
    BmcReport report;
    report.depth = options.depth;
    report.engine = Engine::Bmc;
    report.strictVacuity = options.strictVacuity;

    std::vector<std::string> targetNames;
    for (const auto* prop : ts.checkables()) {
        if (options.property && prop->name != *options.property)
            continue;
        targetNames.push_back(prop->name);
    }

    if (options.property && targetNames.empty())
        throw std::runtime_error("property not found: '" + *options.property + "'");

    if (targetNames.empty()) {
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

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts;
    if (options.enableCoi) {
        coi = CoiPruner(ts).prune(targetNames);
        workTs = &coi->pruned;
    }

    std::vector<const ir::Property*> targets;
    for (const auto* prop : workTs->checkables()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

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

    z3::context ctx;
    z3::solver solver(ctx);
    prover::Z3TsEncoder encoder(*workTs, ctx);
    prover::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < options.depth && (!active.empty() || options.checkVacuity); ++t) {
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
                    Counterexample rawWitness = extractor.extract(solver.get_model(), t);
                    report.results[idx].status = CheckStatus::Covered;
                    report.results[idx].cex =
                        coi ? prover::CounterexampleExtractor::lift(rawWitness, ts, *coi)
                            : std::move(rawWitness);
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
                Counterexample rawCex = extractor.extract(solver.get_model(), t);
                report.results[idx].status = CheckStatus::Fail;
                report.results[idx].cex =
                    coi ? prover::CounterexampleExtractor::lift(rawCex, ts, *coi)
                        : std::move(rawCex);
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
