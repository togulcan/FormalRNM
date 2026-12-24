// SPDX-License-Identifier: MIT
#include "clock_alias.hpp"

#include "diagnostics.hpp"
#include "expr_visitor.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace formalrnm::frontend {

ir::SignalId resolveWireAlias(const ir::TransitionSystem& ts, ir::SignalId id) {
    for (uint32_t hop = 0; hop < 64 && id < ts.signals.size(); ++hop) {
        const auto& sig = ts.signals[id];
        if (sig.kind != ir::SignalKind::Wire || !sig.def || sig.def->op != ir::Op::Var)
            break;
        if (sig.def->var() == id)
            break;
        id = sig.def->var();
    }
    return id;
}

void markClock(ir::TransitionSystem& ts) {
    const auto it = std::find_if(ts.signals.begin(), ts.signals.end(), [](const ir::Signal& s) {
        return s.clockEdge != ir::ClockEdge::None;
    });
    if (it == ts.signals.end())
        return;
    const auto clock = static_cast<ir::SignalId>(it - ts.signals.begin());

    std::vector<bool> isClock(ts.signals.size());
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id)
        isClock[id] = resolveWireAlias(ts, id) == clock;

    auto readsClock = [&](const auto& item) { // a signal or a property
        ir::VisitedSet visited;
        bool found = false;
        item.forEachExpr([&](const ir::ExprPtr& e) {
            ir::forEachVar(e, visited, [&](ir::SignalId v) { found = found || isClock[v]; });
        });
        return found;
    };
    std::string reader; // prefer a name from the source to one of a synthesized monitor
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (isClock[id] || !readsClock(sig))
            continue;
        if (!sig.isMonitor) {
            reader = "'" + sig.name + "'";
            break;
        }
        reader = "an assertion";
    }
    if (reader.empty() || reader == "an assertion") {
        for (const auto& prop : ts.properties) {
            if (readsClock(prop)) {
                reader = "'" + prop.name + "'" + atLocation(prop.location);
                break;
            }
        }
    }

    if (!reader.empty()) {
        ts.signals[clock].clockEdge = ir::ClockEdge::None;
        ts.warnings.push_back("clock '" + ts.signals[clock].name + "' is read as data by " +
                              reader +
                              "; in single-clock mode it then has an arbitrary value in every "
                              "cycle, so failures and covers may be spurious (use --multiclock to "
                              "model its waveform)");
        return;
    }
    const auto edge = ts.signals[clock].clockEdge;
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        if (isClock[id])
            ts.signals[id].clockEdge = edge;
    }
}

} // namespace formalrnm::frontend
