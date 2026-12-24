// SPDX-License-Identifier: MIT
#include "wire_order.hpp"

#include "expr_visitor.hpp"

#include <unordered_set>

namespace formalrnm::smt {

WireOrder computeWireOrder(const ir::TransitionSystem& ts) {
    const size_t n = ts.signals.size();
    auto isWire = [&](ir::SignalId id) {
        return id < n && ts.signals[id].kind == ir::SignalKind::Wire && ts.signals[id].def;
    };

    // Kahn's algorithm: a wire is ready once all wires that it reads have been placed.
    std::vector<size_t> pending(n, 0);
    std::vector<std::vector<ir::SignalId>> readers(n);
    WireOrder out;
    for (ir::SignalId id = 0; id < n; ++id) {
        if (!isWire(id))
            continue;
        std::unordered_set<ir::SignalId> deps;
        ir::forEachVar(ts.signals[id].def, [&](ir::SignalId dep) {
            if (isWire(dep) && deps.insert(dep).second)
                readers[dep].push_back(id);
        });
        pending[id] = deps.size();
        if (deps.empty())
            out.acyclic.push_back(id);
    }
    for (size_t head = 0; head < out.acyclic.size(); ++head) {
        for (ir::SignalId reader : readers[out.acyclic[head]]) {
            if (--pending[reader] == 0)
                out.acyclic.push_back(reader);
        }
    }
    for (ir::SignalId id = 0; id < n; ++id) {
        if (isWire(id) && pending[id] > 0)
            out.cyclic.push_back(id);
    }
    return out;
}

} // namespace formalrnm::smt
