// SPDX-License-Identifier: MIT
//
// Which signals are read by which, and the cycles among them.
#pragma once

#include "expr_visitor.hpp"

#include <cstddef>
#include <functional>
#include <unordered_set>
#include <vector>

namespace formalrnm::ir {

class DependencyGraph {
public:
    explicit DependencyGraph(size_t signalCount) : reads_(signalCount) {}

    /// Adds an edge from `reader` to every signal in `e` for which `accept(id)` holds.
    template <typename Accept>
    void addReads(SignalId reader, const ExprPtr& e, Accept&& accept) {
        std::unordered_set<SignalId> seen;
        forEachVar(e, [&](SignalId id) {
            if (id < reads_.size() && seen.insert(id).second && accept(id))
                reads_[reader].push_back(id);
        });
    }

    const std::vector<SignalId>& readsOf(SignalId id) const { return reads_[id]; }

    /// Calls `fn` with one cycle for every edge that closes one in a depth-first search. Each
    /// signal of the cycle reads the next one, and the last reads the first.
    void forEachCycle(const std::function<void(const std::vector<SignalId>&)>& fn) const;

private:
    std::vector<std::vector<SignalId>> reads_;
};

} // namespace formalrnm::ir
