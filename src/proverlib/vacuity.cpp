// SPDX-License-Identifier: MIT
#include "vacuity.hpp"

#include "coi.hpp"
#include "unrolling_session.hpp"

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
        out.push_back(expr->var());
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

std::optional<uint32_t> VacuityChecker::checkTransitionRelation(uint32_t depth, uint32_t timeoutMs,
                                                                uint64_t rlimit,
                                                                std::string* inconclusive) const {
    if (depth == 0 || !hasCombinationalOrInitCycle(ts_))
        return std::nullopt;

    prover::UnrollingSession session(ts_, timeoutMs, rlimit, "tr");
    session.allowIdleCycles();
    const uint32_t effectiveDepth = session.effectiveDepth(depth);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        session.step(t, /*constrainInit=*/true, /*includeAssumes=*/false);
        const auto res = session.checkConsistent();
        if (res == z3::unsat)
            return t;
        if (res == z3::unknown && inconclusive && inconclusive->empty()) {
            *inconclusive = "could not confirm that the transition relation is satisfiable at " +
                            std::string(ts_.stepName()) + " " + std::to_string(t) +
                            " (solver returned unknown); passing results may be vacuous";
        }
    }
    return std::nullopt;
}

std::optional<uint32_t> VacuityChecker::checkAssumptions(uint32_t depth, bool enableCoi,
                                                         uint32_t timeoutMs,
                                                         uint64_t rlimit) const {
    if (depth == 0 || ts_.assumes().empty())
        return std::nullopt;

    std::optional<CoiResult> coi;
    const ir::TransitionSystem* workTs = &ts_;
    if (enableCoi) {
        coi = CoiPruner(ts_).pruneForAssumes();
        workTs = &coi->pruned;
    }

    prover::UnrollingSession session(*workTs, timeoutMs, rlimit, "a");
    session.allowIdleCycles();
    const uint32_t effectiveDepth = session.effectiveDepth(depth);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        session.step(t, /*constrainInit=*/true);
        if (session.checkConsistent() == z3::unsat)
            return t;
    }
    return std::nullopt;
}

std::string VacuityChecker::transitionConflictMessage(const ir::TransitionSystem& ts, uint32_t t) {
    return std::string("transition relation is unsatisfiable at ") + ts.stepName() + " " +
           std::to_string(t) + " (e.g. combinational loop or contradictory signal definitions)";
}

std::string VacuityChecker::assumptionConflictMessage(const ir::TransitionSystem& ts, uint32_t t) {
    const std::string step = ts.stepName();
    return "assumptions become unsatisfiable at " + step + " " + std::to_string(t) +
           " (assertions from this " + step + " onward pass vacuously)";
}

VacuityReport VacuityChecker::check(const CheckOptions& options) const {
    VacuityReport report;
    report.depth = options.depth;
    report.warnings = ts_.warnings;

    std::vector<const ir::Property*> targets = ts_.asserts();
    if (options.property) {
        targets = ir::selectByPropertyName(targets, *options.property,
                                           [](const ir::Property* p) { return p->name; });
    }

    if (options.property && targets.empty())
        throw std::runtime_error("assertion property not found: '" + *options.property + "'");

    if (options.depth == 0) {
        for (const auto* prop : targets)
            report.properties.push_back({.name = prop->name, .location = prop->location});
        return report;
    }

    std::string trInconclusive;
    const auto trConflict = checkTransitionRelation(options.depth, options.timeoutMs,
                                                    options.rlimit, &trInconclusive);
    if (!trInconclusive.empty())
        report.warnings.push_back(trInconclusive);
    if (trConflict) {
        report.transitionRelationConsistent = false;
        report.trConflictCycle = *trConflict;
        std::string msg = transitionConflictMessage(ts_, *trConflict);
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
    // search to its own minimal cone-of-influence (parallelizable via `options.jobs`).
    if (options.enableCoi) {
        if (auto conflict = checkAssumptions(options.depth, /*enableCoi=*/true, options.timeoutMs,
                                             options.rlimit)) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = *conflict;
        }
        const uint32_t effectiveDepth = report.assumeConflictCycle
                                            ? std::min(options.depth, *report.assumeConflictCycle)
                                            : options.depth;

        report.properties.resize(targets.size());
        prover::UnrollingSession::runParallel(targets.size(), options.jobs, [&](size_t i) {
            const auto* origProp = targets[i];
            PropertyVacuity pv;
            pv.name = origProp->name;
            pv.location = origProp->location;

            prover::ScopedPropertyTarget target(ts_, *origProp, /*enableCoi=*/true);
            prover::UnrollingSession session(*target.ts, options.timeoutMs, options.rlimit, "v");
            const uint32_t propDepth = session.effectiveDepth(effectiveDepth);

            for (uint32_t t = 0; t < propDepth; ++t) {
                session.step(t, /*constrainInit=*/true);
                z3::expr trig = session.encoder().encodePropertyTrigger(t, *target.prop);
                prover::GoalCheckResult chk = session.checkGoal(trig, t, /*extractTrace=*/true);
                if (chk.status == z3::sat) {
                    pv.triggered = true;
                    pv.triggerUnknown = false;
                    pv.detail.clear();
                    pv.firstTriggerCycle = t;
                    pv.witness = target.maybeLift(std::move(*chk.trace), ts_, options.timeoutMs);
                    break;
                }
                if (chk.status == z3::unknown) {
                    pv.triggerUnknown = true;
                    pv.detail = std::move(chk.unknownReason);
                }
            }
            report.properties[i] = std::move(pv);
        });
        for (const auto& pv : report.properties) {
            if (pv.witness && !pv.witness->warning.empty())
                report.warnings.push_back(pv.name + ": " + pv.witness->warning);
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

    prover::UnrollingSession session(ts_, options.timeoutMs, options.rlimit, "v");
    const uint32_t effectiveDepth = session.effectiveDepth(options.depth);

    for (uint32_t t = 0; t < effectiveDepth; ++t) {
        session.step(t, /*constrainInit=*/true);

        if (session.checkConsistent() == z3::unsat) {
            report.assumptionsConsistent = false;
            report.assumeConflictCycle = t;
            break;
        }

        if (pending.empty())
            continue; // keep stepping to detect delayed assumption conflicts

        std::vector<size_t> stillPending;
        stillPending.reserve(pending.size());
        for (size_t idx : pending) {
            z3::expr trig = session.encoder().encodePropertyTrigger(t, *targets[idx]);
            prover::GoalCheckResult chk = session.checkGoal(trig, t, /*extractTrace=*/true);
            if (chk.status == z3::sat) {
                report.properties[idx].triggered = true;
                report.properties[idx].triggerUnknown = false;
                report.properties[idx].detail.clear();
                report.properties[idx].firstTriggerCycle = t;
                report.properties[idx].witness = std::move(*chk.trace);
            } else {
                if (chk.status == z3::unknown) {
                    report.properties[idx].triggerUnknown = true;
                    report.properties[idx].detail = std::move(chk.unknownReason);
                }
                stillPending.push_back(idx);
            }
        }
        pending = std::move(stillPending);
    }

    return report;
}

} // namespace formalrnm
