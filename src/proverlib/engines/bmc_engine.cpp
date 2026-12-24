// SPDX-License-Identifier: MIT
#include "bmc_engine.hpp"

#include "consistency.hpp"
#include "parallel.hpp"
#include "property_search.hpp"
#include "unrolling_session.hpp"

#include <algorithm>
#include <deque>
#include <vector>

namespace formalrnm {

bool BmcEngine::checksAssumptions(const ir::TransitionSystem& ts,
                                  const CheckOptions& options) const {
    // The shared session skips idle cycles in event-driven systems, so there it cannot tell a
    // conflict between assumptions from inputs that have simply stopped changing.
    return !options.enableCoi && !ts.eventDriven;
}

void BmcEngine::run(const ir::TransitionSystem& ts, const Targets& targets,
                    const CheckOptions& options, CheckReport& report) const {
    if (!options.enableCoi) {
        runShared(ts, targets, options, report);
        return;
    }
    // Each property has its own small design, so the searches are independent of each other.
    report.results.resize(targets.size());
    runParallel(targets.size(), options.jobs, [&](size_t i) {
        report.results[i] =
            prover::searchProperty(ts, *targets[i], options, report.assumeConflictCycle);
    });
}

void BmcEngine::runShared(const ir::TransitionSystem& ts, const Targets& targets,
                          const CheckOptions& options, CheckReport& report) const {
    std::deque<prover::PropertySearch> searches;
    std::vector<prover::PropertySearch*> open;
    for (const auto* prop : targets)
        open.push_back(&searches.emplace_back(ts, *prop, options, /*enableCoi=*/false));

    prover::UnrollingSession session(ts, prover::SolverLimits::of(options), "b");
    const uint32_t depth = std::min(session.effectiveDepth(options.depth),
                                    report.assumeConflictCycle.value_or(options.depth));
    const bool findConflict = options.checkVacuity && checksAssumptions(ts, options);

    ConsistencyChecker::Outcome assumptions;

    for (uint32_t t = 0; t < depth && (!open.empty() || findConflict); ++t) {
        session.step(t, /*constrainInit=*/true);
        if (findConflict) {
            const z3::check_result consistent = session.checkConsistent();
            if (consistent == z3::unsat) {
                assumptions.conflictCycle = t;
                break;
            }
            if (consistent == z3::unknown && !assumptions.unknownCycle)
                assumptions.unknownCycle = t;
        }
        for (auto* search : open)
            search->step(session, t);
        std::erase_if(open, [](const auto* search) { return search->decided(); });
    }

    if (findConflict)
        ConsistencyChecker(ts).recordAssumptions(assumptions, report);
    for (auto& search : searches)
        report.results.push_back(search.finish(report.assumeConflictCycle));
}

} // namespace formalrnm
