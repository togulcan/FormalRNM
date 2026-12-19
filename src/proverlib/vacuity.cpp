// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "z3_encoder.hpp"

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

    z3::context ctx;
    z3::solver solver(ctx);
    prover::Z3TsEncoder encoder(*workTs, ctx, "a");

    for (uint32_t t = 0; t < depth; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);
        if (solver.check() == z3::unsat)
            return t;
    }
    return std::nullopt;
}

VacuityReport VacuityChecker::check(const BmcOptions& options) const {
    VacuityReport report;
    report.depth = options.depth;

    std::vector<std::string> targetNames;
    for (const auto* prop : ts_.asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targetNames.push_back(prop->name);
    }

    if (options.property && targetNames.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    if (options.depth == 0) {
        for (const auto* prop : ts_.asserts()) {
            if (options.property && prop->name != *options.property)
                continue;
            report.properties.push_back({.name = prop->name, .location = prop->location});
        }
        return report;
    }

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts_;
    if (options.enableCoi) {
        coi = targetNames.empty() ? CoiPruner(ts_).pruneForAssumes()
                                  : CoiPruner(ts_).prune(targetNames);
        workTs = &coi->pruned;
    }

    std::vector<const ir::Property*> targets;
    for (const auto* prop : workTs->asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    report.properties.resize(targets.size());
    std::vector<size_t> pending;
    pending.reserve(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        report.properties[i].name = targets[i]->name;
        report.properties[i].location = targets[i]->location;
        pending.push_back(i);
    }

    z3::context ctx;
    z3::solver solver(ctx);
    prover::Z3TsEncoder encoder(*workTs, ctx, "v");
    prover::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < options.depth; ++t) {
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
                Counterexample raw = extractor.extract(solver.get_model(), t);
                report.properties[idx].triggered = true;
                report.properties[idx].firstTriggerCycle = t;
                report.properties[idx].witness =
                    coi ? prover::CounterexampleExtractor::lift(raw, ts_, *coi) : std::move(raw);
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
