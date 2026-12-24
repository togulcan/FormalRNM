// SPDX-License-Identifier: MIT
#include "local_signals.hpp"

#include "expr_visitor.hpp"
#include "signal_pruning.hpp"

#include <unordered_set>

namespace formalrnm::frontend {

void LocalSignals::prune(ir::TransitionSystem& ts) const {
    if (locals_.empty())
        return;
    std::vector<bool> isLocal(ts.signals.size(), false);
    for (const auto& local : locals_)
        isLocal[local.id] = true;

    // Everything that a property or a signal of the design depends on is kept.
    std::vector<bool> keep(ts.signals.size(), false);
    std::vector<ir::SignalId> work;
    ir::VisitedSet visited;
    auto addVars = [&](const ir::ExprPtr& e) {
        ir::forEachVar(e, visited, [&](ir::SignalId id) { work.push_back(id); });
    };
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (!isLocal[id])
            work.push_back(id);
    }
    for (const auto& p : ts.properties)
        p.forEachExpr(addVars);
    while (!work.empty()) {
        const ir::SignalId id = work.back();
        work.pop_back();
        if (keep[id])
            continue;
        keep[id] = true;
        ts.signals[id].forEachExpr(addVars);
    }

    std::unordered_set<std::string> issued;
    for (const auto& local : locals_) {
        if (keep[local.id] && !local.warning.empty() && issued.insert(local.warning).second)
            ts.warnings.push_back(local.warning);
    }
    ir::keepSignals(ts, keep);
}

} // namespace formalrnm::frontend
