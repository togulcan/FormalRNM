// SPDX-License-Identifier: MIT
#include "loop_check.hpp"

#include "bit_dependency.hpp"
#include "convert.hpp"
#include "dependency_graph.hpp"
#include "expr_visitor.hpp"

#include <string>
#include <utility>

namespace formalrnm::frontend {

bool hasWireSelfLoop(const ir::TransitionSystem& ts, ir::SignalId id) {
    const auto& sig = ts.signals.at(id);
    bool readsItself = false;
    ir::forEachVar(sig.def, [&](ir::SignalId v) { readsItself = readsItself || v == id; });
    return readsItself && ir::hasBitLevelSelfLoop(sig, id);
}

void rejectCombinationalLoops(const ir::TransitionSystem& ts) {
    ir::DependencyGraph graph(ts.signals.size());
    for (ir::SignalId id = 0; id < ts.signals.size(); ++id) {
        const auto& sig = ts.signals[id];
        if (sig.kind == ir::SignalKind::Wire)
            graph.addReads(id, sig.def, [&](ir::SignalId dep) {
                return dep != id || ir::hasBitLevelSelfLoop(sig, id);
            });
        else if (sig.kind == ir::SignalKind::State)
            graph.addReads(id, sig.init, [](ir::SignalId) { return true; });
    }
    graph.forEachCycle([&](const std::vector<ir::SignalId>& cycle) {
        std::string path;
        for (ir::SignalId id : cycle)
            path += ts.signals[id].name + " -> ";
        const auto& first = ts.signals[cycle.front()];
        throw ConvertError(std::string(first.kind == ir::SignalKind::State ? "cyclic initial value"
                                                                           : "combinational loop") +
                           " detected: " + path + first.name);
    });
}

} // namespace formalrnm::frontend
