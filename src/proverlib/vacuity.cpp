// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "cex_extractor.hpp"
#include "coi.hpp"
#include "z3_encoder.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace formalrnm {

namespace {

void collectDeps(const ir::ExprPtr& expr, std::vector<ir::SignalId>& out,
                 std::unordered_set<const ir::Expr*>& visited) {
    if (!expr || !visited.insert(expr.get()).second)
        return;
    if (expr->op == ir::Op::Var) {
        out.push_back(expr->var);
        return;
    }
    for (const auto& arg : expr->args)
        collectDeps(arg, out, visited);
}

} // namespace

VacuityChecker::VacuityChecker(const ir::TransitionSystem& ts) : ts_(ts) {}

bool VacuityChecker::hasCombinationalOrInitCycle(const ir::TransitionSystem& ts) {
    const size_t n = ts.signals.size();
    std::vector<std::vector<ir::SignalId>> adj(n);
    for (ir::SignalId id = 0; id < n; ++id) {
        const auto& sig = ts.signals[id];
        ir::ExprPtr root;
        if (sig.kind == ir::SignalKind::Wire)
            root = sig.def;
        else if (sig.kind == ir::SignalKind::State)
            root = sig.init;
        if (!root)
            continue;
        std::unordered_set<const ir::Expr*> visited;
        collectDeps(root, adj[id], visited);
    }

    // 3-color DFS: 0 = unvisited, 1 = visiting, 2 = done.
    std::vector<uint8_t> color(n, 0);
    std::function<bool(ir::SignalId)> dfs = [&](ir::SignalId u) -> bool {
        color[u] = 1;
        for (ir::SignalId v : adj[u]) {
            if (v >= n)
                continue;
            if (color[v] == 1)
                return true;
            if (color[v] == 0 && dfs(v))
                return true;
        }
        color[u] = 2;
        return false;
    };

    for (ir::SignalId id = 0; id < n; ++id) {
        if (color[id] == 0 && !adj[id].empty() && dfs(id))
            return true;
    }
    return false;
}

std::optional<uint32_t> VacuityChecker::checkTransitionRelation(uint32_t depth) const {
    if (depth == 0 || !hasCombinationalOrInitCycle(ts_))
        return std::nullopt;

    const uint32_t effectiveDepth = ts_.hasState() ? depth : std::min(depth, 1u);

    z3::context ctx;
    z3::solver solver(ctx, z3::solver::simple{});
    prover::Z3TsEncoder encoder(ts_, ctx, "tr");

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        encoder.assertCycleConstraints(solver, t, /*constrainInit=*/true,
                                       /*includeAssumes=*/false);
        if (solver.check() == z3::unsat)
            return t;
    }
    return std::nullopt;
}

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
    const uint32_t effectiveDepth = workTs->hasState() ? depth : std::min(depth, 1u);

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
    report.warnings = ts_.warnings;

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

    if (auto trConflict = checkTransitionRelation(options.depth)) {
        report.transitionRelationConsistent = false;
        report.trConflictCycle = *trConflict;
        std::string msg = "transition relation is unsatisfiable at cycle " +
                          std::to_string(*trConflict) +
                          " (e.g. combinational loop or contradictory signal definitions)";
        report.warnings.push_back(msg);
        for (const auto* prop : targets) {
            report.properties.push_back({
                .name = prop->name,
                .location = prop->location,
                .triggered = false,
                .triggerUnknown = true,
                .detail = msg,
            });
        }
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

            const uint32_t propDepth =
                coi.pruned.hasState() ? effectiveDepth : std::min(effectiveDepth, 1u);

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
                z3::check_result chk = solver.check();
                if (chk == z3::sat) {
                    Counterexample raw = extractor.extract(solver.get_model(), t);
                    pv.triggered = true;
                    pv.triggerUnknown = false;
                    pv.detail.clear();
                    pv.firstTriggerCycle = t;
                    pv.witness =
                        prover::CounterexampleExtractor::lift(raw, ts_, coi, &report.warnings);
                    solver.pop();
                    break;
                }
                if (chk == z3::unknown) {
                    pv.triggerUnknown = true;
                    pv.detail = solver.reason_unknown();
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

    const uint32_t effectiveDepth = ts_.hasState() ? options.depth : std::min(options.depth, 1u);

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
            z3::check_result chk = solver.check();
            if (chk == z3::sat) {
                report.properties[idx].triggered = true;
                report.properties[idx].triggerUnknown = false;
                report.properties[idx].detail.clear();
                report.properties[idx].firstTriggerCycle = t;
                report.properties[idx].witness = extractor.extract(solver.get_model(), t);
            } else {
                if (chk == z3::unknown) {
                    report.properties[idx].triggerUnknown = true;
                    report.properties[idx].detail = solver.reason_unknown();
                }
                stillPending.push_back(idx);
            }
            solver.pop();
        }
        pending = std::move(stillPending);
    }

    return report;
}

} // namespace formalrnm
