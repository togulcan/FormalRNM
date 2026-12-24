// SPDX-License-Identifier: MIT
#include "dependency_graph.hpp"

#include <algorithm>
#include <cstdint>

namespace formalrnm::ir {

void DependencyGraph::forEachCycle(
    const std::function<void(const std::vector<SignalId>&)>& fn) const {
    enum class Mark : uint8_t { New, OnPath, Done };
    std::vector<Mark> marks(reads_.size(), Mark::New);
    // An explicit stack: chains of wires can be longer than the call stack allows.
    std::vector<SignalId> path;
    std::vector<size_t> nextEdge;
    auto enter = [&](SignalId id) {
        marks[id] = Mark::OnPath;
        path.push_back(id);
        nextEdge.push_back(0);
    };
    for (SignalId root = 0; root < reads_.size(); ++root) {
        if (marks[root] != Mark::New)
            continue;
        enter(root);
        while (!path.empty()) {
            const SignalId cur = path.back();
            if (nextEdge.back() == reads_[cur].size()) {
                marks[cur] = Mark::Done;
                path.pop_back();
                nextEdge.pop_back();
                continue;
            }
            const SignalId dep = reads_[cur][nextEdge.back()++];
            if (marks[dep] == Mark::New)
                enter(dep);
            else if (marks[dep] == Mark::OnPath)
                fn({std::find(path.begin(), path.end(), dep), path.end()});
        }
    }
}

} // namespace formalrnm::ir
