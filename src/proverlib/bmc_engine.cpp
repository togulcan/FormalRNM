// SPDX-License-Identifier: MIT
#include "bmc_engine.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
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

    std::vector<std::string> targetNames;
    for (const auto* prop : ts.asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targetNames.push_back(prop->name);
    }

    if (options.property && targetNames.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts;
    if (options.enableCoi && !targetNames.empty()) {
        coi = CoiPruner(ts).prune(targetNames);
        workTs = &coi->pruned;
    }

    std::vector<const ir::Property*> targets;
    for (const auto* prop : workTs->asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    report.results.resize(targets.size());
    std::vector<size_t> active;
    active.reserve(targets.size());
    for (size_t i = 0; i < targets.size(); ++i) {
        report.results[i].name = targets[i]->name;
        report.results[i].location = targets[i]->location;
        report.results[i].status = CheckStatus::Pass;
        active.push_back(i);
    }

    if (targets.empty() || options.depth == 0)
        return report;

    z3::context ctx;
    z3::solver solver(ctx);
    detail::Z3TsEncoder encoder(*workTs, ctx);
    detail::CounterexampleExtractor extractor(encoder);

    for (uint32_t t = 0; t < options.depth && !active.empty(); ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true);

        std::vector<size_t> stillActive;
        stillActive.reserve(active.size());

        for (size_t idx : active) {
            const auto* prop = targets[idx];
            z3::expr viol = encoder.encodePropertyViolation(t, *prop);
            encoder.flushAux(solver);

            solver.push();
            solver.add(viol);

            z3::check_result res = solver.check();
            if (res == z3::sat) {
                Counterexample rawCex = extractor.extract(solver.get_model(), t);
                report.results[idx].status = CheckStatus::Fail;
                report.results[idx].cex =
                    coi ? detail::CounterexampleExtractor::lift(rawCex, ts, *coi)
                        : std::move(rawCex);
            } else if (res == z3::unknown) {
                report.results[idx].status = CheckStatus::Unknown;
                report.results[idx].detail = solver.reason_unknown();
            } else {
                stillActive.push_back(idx);
            }

            solver.pop();
        }

        active = std::move(stillActive);
    }

    return report;
}

} // namespace formalrnm
