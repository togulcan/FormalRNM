// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "z3_encoder.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

VacuityChecker::VacuityChecker(const ir::TransitionSystem& ts) : ts_(ts) {}

std::optional<uint32_t> VacuityChecker::checkAssumptions(uint32_t depth, bool enableCoi) const {
    if (depth == 0 || ts_.assumes().empty())
        return std::nullopt;

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts_;
    if (enableCoi) {
        coi = CoiPruner(ts_).pruneForAssumes();
        workTs = &coi->pruned;
    }

    // Purely combinational assumption cones repeat identically each cycle.
    bool hasState = false;
    for (const auto& sig : workTs->signals) {
        if (sig.kind == ir::SignalKind::State) {
            hasState = true;
            break;
        }
    }
    const uint32_t effectiveDepth = hasState ? depth : std::min(depth, 1u);

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(*workTs, ctx, "a");

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);
        if (solver.check() == z3::unsat)
            return t;
    }
    return std::nullopt;
}

VacuityReport VacuityChecker::check(const BmcOptions& options) const {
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
    // search to its own minimal cone-of-influence so unrelated subsystems stay pruned.
    if (options.enableCoi) {
        if (auto conflict = checkAssumptions(options.depth, /*enableCoi=*/true)) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = *conflict;
        }
        const uint32_t effectiveDepth = report.assumeConflictCycle
                                            ? std::min(options.depth, *report.assumeConflictCycle)
                                            : options.depth;

        report.properties.reserve(targets.size());
        for (const auto* origProp : targets) {
            PropertyVacuity pv;
            pv.name = origProp->name;
            pv.location = origProp->location;

            CoiResult coi = CoiPruner(ts_).prune({origProp->name});
            const ir::Property* workProp = nullptr;
            for (const auto* p : coi.pruned.asserts()) {
                if (p->name == origProp->name) {
                    workProp = p;
                    break;
                }
            }
            if (!workProp)
                throw std::logic_error("COI pruning dropped target assertion: " + origProp->name);

            bool hasState = false;
            for (const auto& sig : coi.pruned.signals) {
                if (sig.kind == ir::SignalKind::State) {
                    hasState = true;
                    break;
                }
            }
            const uint32_t propDepth = hasState ? effectiveDepth : std::min(effectiveDepth, 1u);

            z3::context ctx;
            z3::solver solver(ctx, z3::solver::simple{});
            prover::Z3TsEncoder encoder(coi.pruned, ctx, "v");
            prover::CounterexampleExtractor extractor(encoder);

            for (uint32_t t = 0; t < propDepth; ++t) {
                encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);
                z3::expr trig = encoder.encodePropertyTrigger(t, *workProp);
                encoder.flushAux(solver);

                solver.push();
                solver.add(trig);
                if (solver.check() == z3::sat) {
                    Counterexample raw = extractor.extract(solver.get_model(), t);
                    pv.triggered = true;
                    pv.firstTriggerCycle = t;
                    pv.witness = prover::CounterexampleExtractor::lift(raw, ts_, coi);
                    solver.pop();
                    break;
                }
                solver.pop();
            }

            report.properties.push_back(std::move(pv));
        }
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

    bool hasState = false;
    for (const auto& sig : ts_.signals) {
        if (sig.kind == ir::SignalKind::State) {
            hasState = true;
            break;
        }
    }
    const uint32_t effectiveDepth = hasState ? options.depth : std::min(options.depth, 1u);

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(ts_, ctx, "v");
    prover::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);

        if (solver.check() == z3::unsat) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = t;
            break;
        }

        if (pending.empty())
            continue; // keep stepping to detect delayed assumption conflicts

        std::vector<size_t> stillPending;
        stillPending.reserve(pending.size());
        for (size_t idx : pending) {
            z3::expr trig = encoder.encodePropertyTrigger(t, *targets[idx]);
            encoder.flushAux(solver);

            solver.push();
            solver.add(trig);
            if (solver.check() == z3::sat) {
                report.properties[idx].triggered = true;
                report.properties[idx].firstTriggerCycle = t;
                report.properties[idx].witness = extractor.extract(solver.get_model(), t);
            } else {
                stillPending.push_back(idx);
            }
            solver.pop();
        }
        pending = std::move(stillPending);
    }

    return report;
}

} // namespace formalrnm
