// SPDX-License-Identifier: MIT
#include "consistency.hpp"

#include "bit_dependency.hpp"
#include "coi.hpp"
#include "dependency_graph.hpp"
#include "unrolling_session.hpp"

namespace formalrnm {

namespace {

ConsistencyChecker::Outcome searchConflict(const ir::TransitionSystem& ts,
                                           const CheckOptions& options, const char* symPrefix,
                                           bool includeAssumes) {
    prover::UnrollingSession session(ts, prover::SolverLimits::of(options), symPrefix);
    session.allowIdleCycles();
    const uint32_t depth = session.effectiveDepth(options.depth);

    ConsistencyChecker::Outcome outcome;
    for (uint32_t t = 0; t < depth && !outcome.conflictCycle; ++t) {
        session.step(t, /*constrainInit=*/true, includeAssumes);
        const z3::check_result res = session.checkConsistent();
        if (res == z3::unsat)
            outcome.conflictCycle = t;
        else if (res == z3::unknown && !outcome.unknownCycle)
            outcome.unknownCycle = t;
    }
    return outcome;
}

} // namespace

bool ConsistencyChecker::hasCombinationalOrInitCycle(const ir::TransitionSystem& ts) {
    ir::DependencyGraph graph(ts.signals.size());
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        const auto any = [](ir::SignalId) { return true; };
        // Bits of a wire that are computed from other bits of it can still be ordered.
        const auto unlessOrdered = [&](ir::SignalId dep) {
            return dep != id || ir::hasBitLevelSelfLoop(sig, id);
        };
        if (sig.kind == ir::SignalKind::Wire && sig.def)
            graph.addReads(id, sig.def, unlessOrdered);
        else if (sig.kind == ir::SignalKind::State && sig.init)
            graph.addReads(id, sig.init, any);
    }
    bool found = false;
    graph.forEachCycle([&](const auto&) { found = true; });
    return found;
}

ConsistencyChecker::Outcome ConsistencyChecker::checkTransitionRelation(
    const CheckOptions& options) const {
    if (options.depth == 0 || !hasCombinationalOrInitCycle(ts_))
        return {};
    return searchConflict(ts_, options, "tr", /*includeAssumes=*/false);
}

ConsistencyChecker::Outcome ConsistencyChecker::checkAssumptions(
    const CheckOptions& options) const {
    if (options.depth == 0 || ts_.assumes().empty())
        return {};
    if (!options.enableCoi)
        return searchConflict(ts_, options, "a", /*includeAssumes=*/true);
    const CoiResult coi = CoiPruner(ts_).pruneForAssumes();
    return searchConflict(coi.pruned, options, "a", /*includeAssumes=*/true);
}

void ConsistencyChecker::recordTransitionRelation(const Outcome& outcome,
                                                  ConsistencyReport& report) const {
    if (outcome.unknownCycle) {
        report.warnings.push_back(
            inconclusiveMessage("the transition relation is", *outcome.unknownCycle));
    }
    if (outcome.conflictCycle) {
        report.transitionRelationConsistent = false;
        report.trConflictCycle = outcome.conflictCycle;
        report.warnings.push_back(transitionConflictMessage(*outcome.conflictCycle));
    }
}

void ConsistencyChecker::recordAssumptions(const Outcome& outcome,
                                           ConsistencyReport& report) const {
    if (outcome.unknownCycle) {
        report.warnings.push_back(
            inconclusiveMessage("the assumptions are", *outcome.unknownCycle));
    }
    if (outcome.conflictCycle) {
        report.assumptionsConsistent = false;
        report.assumeConflictCycle = outcome.conflictCycle;
        report.warnings.push_back("assumptions become unsatisfiable" + at(*outcome.conflictCycle) +
                                  " (assertions from this " + ts_.stepName() +
                                  " onward pass vacuously)");
    }
}

std::string ConsistencyChecker::transitionConflictMessage(uint32_t cycle) const {
    return "transition relation is unsatisfiable" + at(cycle) +
           " (e.g. combinational loop or contradictory signal definitions)";
}

std::string ConsistencyChecker::at(uint32_t cycle) const {
    return std::string(" at ") + ts_.stepName() + " " + std::to_string(cycle);
}

std::string ConsistencyChecker::inconclusiveMessage(const std::string& what,
                                                    uint32_t cycle) const {
    return "could not confirm that " + what + " satisfiable" + at(cycle) +
           " (solver returned unknown); passing results may be vacuous";
}

} // namespace formalrnm
