// SPDX-License-Identifier: MIT
#include "kinduction_engine.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "z3_encoder.hpp"

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm {

PropertyResult KInductionEngine::proveSingleProperty(const ir::TransitionSystem& origTs,
                                                     const ir::Property& origProp,
                                                     const BmcOptions& options) {
    PropertyResult res;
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
    z3::solver baseSolver(ctx);
    z3::solver indSolver(ctx);
    detail::Z3TsEncoder baseEnc(*workTs, ctx, "b");
    detail::Z3TsEncoder indEnc(*workTs, ctx, "i");
    detail::CounterexampleExtractor baseExtractor(baseEnc);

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
            res.cex = coi ? detail::CounterexampleExtractor::lift(rawCex, origTs, *coi)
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
    return res;
}

BmcReport KInductionEngine::check(const ir::TransitionSystem& ts, const BmcOptions& options) const {
    BmcReport report;
    report.depth = options.depth;
    report.engine = Engine::KInduction;

    std::vector<const ir::Property*> targets;
    for (const auto* prop : ts.asserts()) {
        if (options.property && prop->name != *options.property)
            continue;
        targets.push_back(prop);
    }

    if (options.property && targets.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    report.results.reserve(targets.size());
    for (const auto* prop : targets)
        report.results.push_back(proveSingleProperty(ts, *prop, options));

    return report;
}

} // namespace formalrnm
