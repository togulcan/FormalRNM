// SPDX-License-Identifier: MIT
#include "coi.hpp"

#include <stdexcept>

namespace formalrnm {

CoiPruner::CoiPruner(const ir::TransitionSystem& ts) : ts_(ts) {}

void CoiPruner::collectExprVars(const ir::ExprPtr& expr, std::vector<bool>& live,
                                std::queue<ir::SignalId>& worklist,
                                std::unordered_set<const ir::Expr*>& visited) {
    if (!expr || !visited.insert(expr.get()).second)
        return;

    if (expr->op == ir::Op::Var) {
        if (expr->var() < live.size() && !live[expr->var()]) {
            live[expr->var()] = true;
            worklist.push(expr->var());
        }
        return;
    }
    for (const auto& arg : expr->args)
        collectExprVars(arg, live, worklist, visited);
}

ir::ExprPtr CoiPruner::remapExpr(const ir::ExprPtr& expr,
                                 const std::vector<std::optional<ir::SignalId>>& origToPruned,
                                 std::unordered_map<const ir::Expr*, ir::ExprPtr>& memo) {
    if (!expr)
        return nullptr;
    if (auto it = memo.find(expr.get()); it != memo.end())
        return it->second;

    ir::ExprPtr out;
    if (expr->op == ir::Op::Var) {
        auto mapped = origToPruned.at(expr->var());
        out = ir::mkVar(*mapped, expr->sort);
    } else if (expr->isConst()) {
        out = expr;
    } else {
        auto copy = std::make_shared<ir::Expr>(*expr);
        copy->args.clear();
        copy->args.reserve(expr->args.size());
        for (const auto& arg : expr->args)
            copy->args.push_back(remapExpr(arg, origToPruned, memo));
        out = std::move(copy);
    }

    memo.emplace(expr.get(), out);
    return out;
}

CoiResult CoiPruner::buildResult(const std::vector<const ir::Property*>& keptProps) const {
    CoiResult result;
    result.originalSignalCount = ts_.signals.size();
    result.origToPruned.assign(ts_.signals.size(), std::nullopt);

    std::vector<bool> live(ts_.signals.size(), false);
    std::queue<ir::SignalId> worklist;
    std::unordered_set<const ir::Expr*> visitedExprs;

    for (const auto* prop : keptProps) {
        collectExprVars(prop->enable, live, worklist, visitedExprs);
        collectExprVars(prop->antecedent, live, worklist, visitedExprs);
        collectExprVars(prop->cond, live, worklist, visitedExprs);
    }

    // Backward BFS through Wire::def, State::init, and State::next.
    while (!worklist.empty()) {
        ir::SignalId id = worklist.front();
        worklist.pop();
        const auto& sig = ts_.signals[id];
        if (sig.kind == ir::SignalKind::Wire) {
            collectExprVars(sig.def, live, worklist, visitedExprs);
        } else if (sig.kind == ir::SignalKind::State) {
            collectExprVars(sig.init, live, worklist, visitedExprs);
            collectExprVars(sig.next, live, worklist, visitedExprs);
        }
    }

    // Build compact pruned TransitionSystem.
    result.pruned.top = ts_.top;
    result.pruned.warnings = ts_.warnings;
    result.pruned.eventDriven = ts_.eventDriven;

    for (ir::SignalId origId = 0; origId < ts_.signals.size(); ++origId) {
        if (!live[origId])
            continue;
        ir::Signal copy = ts_.signals[origId];
        copy.def = nullptr;
        copy.next = nullptr;
        copy.init = nullptr;
        ir::SignalId newId = result.pruned.addSignal(std::move(copy));
        result.origToPruned[origId] = newId;
        result.prunedToOrig.push_back(origId);
    }
    result.prunedSignalCount = result.pruned.signals.size();

    std::unordered_map<const ir::Expr*, ir::ExprPtr> remapMemo;
    for (ir::SignalId newId = 0; newId < result.pruned.signals.size(); ++newId) {
        const auto& origSig = ts_.signals[result.prunedToOrig[newId]];
        auto& dstSig = result.pruned.signals[newId];
        if (origSig.def)
            dstSig.def = remapExpr(origSig.def, result.origToPruned, remapMemo);
        if (origSig.next)
            dstSig.next = remapExpr(origSig.next, result.origToPruned, remapMemo);
        if (origSig.init)
            dstSig.init = remapExpr(origSig.init, result.origToPruned, remapMemo);
    }

    result.pruned.properties.reserve(keptProps.size());
    for (const auto* p : keptProps) {
        ir::Property copy = *p;
        copy.enable = remapExpr(p->enable, result.origToPruned, remapMemo);
        copy.antecedent = remapExpr(p->antecedent, result.origToPruned, remapMemo);
        copy.cond = remapExpr(p->cond, result.origToPruned, remapMemo);
        result.pruned.properties.push_back(std::move(copy));
    }

    return result;
}

CoiResult CoiPruner::prune(const std::vector<std::string>& targetProperties) const {
    std::unordered_set<std::string> targetSet(targetProperties.begin(), targetProperties.end());
    std::vector<const ir::Property*> keptProps;
    for (const auto& prop : ts_.properties) {
        bool keep = false;
        if (prop.kind == ir::Property::Kind::Assume) {
            keep = true; // preserve all assumes for vacuity soundness
        } else if (targetSet.empty() || targetSet.contains(prop.name)) {
            keep = true;
        }
        if (keep)
            keptProps.push_back(&prop);
    }
    return buildResult(keptProps);
}

CoiResult CoiPruner::pruneTo(const std::vector<const ir::Property*>& targets) const {
    const std::unordered_set<const ir::Property*> wanted(targets.begin(), targets.end());
    std::vector<const ir::Property*> keptProps;
    size_t found = 0;
    for (const auto& prop : ts_.properties) {
        const bool isTarget = wanted.contains(&prop);
        found += isTarget ? 1 : 0;
        if (isTarget || prop.kind == ir::Property::Kind::Assume)
            keptProps.push_back(&prop);
    }
    if (found != wanted.size())
        throw std::logic_error("COI target is not a property of this transition system");
    return buildResult(keptProps);
}

CoiResult CoiPruner::pruneForAssumes() const {
    return buildResult(ts_.assumes());
}

CoiResult pruneConeOfInfluence(const ir::TransitionSystem& ts,
                               const std::vector<std::string>& targetAssertions) {
    return CoiPruner(ts).prune(targetAssertions);
}

} // namespace formalrnm
