// SPDX-License-Identifier: MIT
#include "definition_order.hpp"

#include "expr_visitor.hpp"

#include <cstddef>
#include <unordered_set>

namespace formalrnm::ir {

DefinitionOrder orderDefinitions(const std::vector<ExprPtr>& definitions) {
    const size_t n = definitions.size();
    auto isDefined = [&](SignalId id) { return id < n && definitions[id]; };

    // Kahn's algorithm: a signal is ready once all signals that it reads have been placed.
    std::vector<size_t> pending(n, 0);
    std::vector<std::vector<SignalId>> readers(n);
    DefinitionOrder out;
    for (SignalId id = 0; id < n; ++id) {
        if (!isDefined(id))
            continue;
        std::unordered_set<SignalId> deps;
        forEachVar(definitions[id], [&](SignalId dep) {
            if (isDefined(dep) && deps.insert(dep).second)
                readers[dep].push_back(id);
        });
        pending[id] = deps.size();
        if (deps.empty())
            out.acyclic.push_back(id);
    }
    for (size_t head = 0; head < out.acyclic.size(); ++head) {
        for (SignalId reader : readers[out.acyclic[head]]) {
            if (--pending[reader] == 0)
                out.acyclic.push_back(reader);
        }
    }
    for (SignalId id = 0; id < n; ++id) {
        if (isDefined(id) && pending[id] > 0)
            out.cyclic.push_back(id);
    }
    return out;
}

} // namespace formalrnm::ir
