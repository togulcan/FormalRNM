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

void stepPropertyAtCycle(z3::solver& solver, prover::Z3TsEncoder& encoder,
                         prover::CounterexampleExtractor& extractor, uint32_t t,
                         const ir::Property& prop, const BmcOptions& options,
                         PropertyCheckState& st, const ir::TransitionSystem* origTs,
                         const CoiResult* coi, std::vector<std::string>& warnings) {
    if (prop.kind == ir::Property::Kind::Cover) {
        z3::expr hit = encoder.encodeCoverHit(t, prop);
        encoder.flushAux(solver);

        solver.push();
        solver.add(hit);
        z3::check_result chk = solver.check();
        if (chk == z3::sat) {
            Counterexample rawWitness = extractor.extract(solver.get_model(), t);
            st.result.status = CheckStatus::Covered;
            st.result.cex = (coi && origTs)
                                ? prover::CounterexampleExtractor::lift(rawWitness, *origTs, *coi,
                                                                        &warnings)
                                : std::move(rawWitness);
            st.decided = true;
        } else if (chk == z3::unknown) {
            st.result.status = CheckStatus::Unknown;
            st.result.detail = solver.reason_unknown();
            st.decided = true;
        }
        solver.pop();
        return;
    }

    z3::expr viol = encoder.encodePropertyViolation(t, prop);
    encoder.flushAux(solver);

    solver.push();
    solver.add(viol);
    z3::check_result chk = solver.check();
    if (chk == z3::sat) {
        Counterexample rawCex = extractor.extract(solver.get_model(), t);
        st.result.status = CheckStatus::Fail;
        st.result.cex = (coi && origTs)
                            ? prover::CounterexampleExtractor::lift(rawCex, *origTs, *coi,
                                                                    &warnings)
                            : std::move(rawCex);
        st.triggered = true;
        st.decided = true;
    } else if (chk == z3::unknown) {
        st.result.status = CheckStatus::Unknown;
        st.result.detail = solver.reason_unknown();
        st.decided = true;
    }
    solver.pop();

    if (chk == z3::unsat && options.checkVacuity && !st.triggered) {
        z3::expr trig = encoder.encodePropertyTrigger(t, prop);
        encoder.flushAux(solver);
        solver.push();
        solver.add(trig);
        z3::check_result trigChk = solver.check();
        if (trigChk == z3::sat) {
            st.triggered = true;
            st.triggerUnknown = false;
        } else if (trigChk == z3::unknown) {
            st.triggerUnknown = true;
            st.triggerUnknownReason = solver.reason_unknown();
        }
        solver.pop();
    }
}

void finalizePropertyState(PropertyCheckState& st, const BmcOptions& options,
                           std::optional<uint32_t> assumeConflictCycle,
                           std::vector<std::string>& warnings) {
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
            warnings.push_back("vacuity check for property '" + res.name + "' is inconclusive: " +
                               res.detail);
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
            warnings.push_back("property '" + res.name + "' is vacuous: " + res.detail);
        }
    }
}

PropertyResult checkSinglePropertyCoi(const ir::TransitionSystem& origTs,
                                      const ir::Property& origProp, const BmcOptions& options,
                                      std::optional<uint32_t> assumeConflictCycle,
                                      std::vector<std::string>& warnings) {
    PropertyCheckState st = makeInitialState(origProp);
    if (options.depth == 0)
        return std::move(st.result);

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
    if (!coi.pruned.hasState() && effectiveDepth > 1)
        effectiveDepth = 1;

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(coi.pruned, ctx);
    prover::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < effectiveDepth && !st.decided; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);
        stepPropertyAtCycle(solver, encoder, extractor, t, *workProp, options, st, &origTs, &coi,
                            warnings);
    }

    finalizePropertyState(st, options, assumeConflictCycle, warnings);
    return std::move(st.result);
}

} // namespace

BmcReport BmcEngine::check(const ir::TransitionSystem& ts, const BmcOptions& options) const {
    BmcReport report;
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

    if (targets.empty()) {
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
            report.results.push_back(checkSinglePropertyCoi(ts, *prop, options,
                                                            report.assumeConflictCycle,
                                                            report.warnings));
        }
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

    const uint32_t effectiveDepth = ts.hasState() ? options.depth : std::min(options.depth, 1u);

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
            stepPropertyAtCycle(solver, encoder, extractor, t, *targets[idx], options, states[idx],
                                /*origTs=*/nullptr, /*coi=*/nullptr, report.warnings);
            if (!states[idx].decided)
                stillActive.push_back(idx);
        }

        active = std::move(stillActive);
    }

    report.results.reserve(targets.size());
    for (auto& st : states) {
        finalizePropertyState(st, options, report.assumeConflictCycle, report.warnings);
        report.results.push_back(std::move(st.result));
    }

    return report;
}

} // namespace formalrnm
