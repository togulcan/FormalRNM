// SPDX-License-Identifier: MIT
#include "coi.hpp"

#include "expr_visitor.hpp"
#include "signal_remapper.hpp"

#include <stdexcept>
#include <unordered_set>

namespace formalrnm {

namespace {

/// Marks every signal that can influence the given properties, now or through earlier cycles.
std::vector<bool> liveSignals(const ir::TransitionSystem& ts,
                              const std::vector<const ir::Property*>& props) {
    std::vector<bool> live(ts.signals.size(), false);
    std::vector<ir::SignalId> worklist;
    ir::VisitedSet visited;
    auto markVars = [&](const ir::ExprPtr& e) {
        ir::forEachVar(e, visited, [&](ir::SignalId id) {
            if (id < live.size() && !live[id]) {
                live[id] = true;
                worklist.push_back(id);
            }
        });
    };
    for (const auto* p : props)
        p->forEachExpr(markVars);
    while (!worklist.empty()) {
        const ir::SignalId id = worklist.back();
        worklist.pop_back();
        ts.signals[id].forEachExpr(markVars);
    }
    return live;
}

} // namespace

CoiPruner::CoiPruner(const ir::TransitionSystem& ts) : ts_(ts) {}

CoiResult CoiPruner::buildResult(const std::vector<const ir::Property*>& keptProps) const {
    CoiResult result;
    result.originalSignalCount = ts_.signals.size();
    result.origToPruned.assign(ts_.signals.size(), std::nullopt);
    result.pruned = ts_.withoutContents();

    const std::vector<bool> live = liveSignals(ts_, keptProps);
    for (ir::SignalId origId = 0; origId < ts_.signals.size(); ++origId) {
        if (!live[origId])
            continue;
        result.origToPruned[origId] = result.pruned.addSignal(ts_.signals[origId]);
        result.prunedToOrig.push_back(origId);
    }
    result.prunedSignalCount = result.pruned.signals.size();

    result.pruned.properties.reserve(keptProps.size());
    for (const auto* p : keptProps)
        result.pruned.properties.push_back(*p);

    ir::SignalRemapper remapper(result.origToPruned);
    result.pruned.forEachExpr([&](ir::ExprPtr& e) { e = remapper.remap(e); });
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
