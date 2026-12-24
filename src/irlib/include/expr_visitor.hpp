// SPDX-License-Identifier: MIT
//
// Traversal helpers for expression DAGs. Subexpressions are shared heavily, so every traversal must
// remember the nodes it has seen; walking a DAG as if it were a tree can take exponential time.
#pragma once

#include "expr.hpp"

#include <unordered_set>

namespace formalrnm::ir {

using VisitedSet = std::unordered_set<const Expr*>;

/// Calls `fn(id)` for every signal reference below `e`, in depth-first order and once per node.
/// Nodes in `visited` are skipped, so one set can be shared between several roots.
template <typename Fn>
void forEachVar(const ExprPtr& e, VisitedSet& visited, Fn&& fn) {
    if (!e || !visited.insert(e.get()).second)
        return;
    if (e->op == Op::Var) {
        fn(e->var());
        return;
    }
    for (const auto& a : e->args)
        forEachVar(a, visited, fn);
}

template <typename Fn>
void forEachVar(const ExprPtr& e, Fn&& fn) {
    VisitedSet visited;
    forEachVar(e, visited, fn);
}

/// True if `pred` holds for `e` or any node below it. `visited` must hold only nodes for which the
/// answer was "no".
template <typename Pred>
bool anyNode(const ExprPtr& e, VisitedSet& visited, Pred&& pred) {
    if (!e || !visited.insert(e.get()).second)
        return false;
    if (pred(*e))
        return true;
    for (const auto& a : e->args) {
        if (anyNode(a, visited, pred))
            return true;
    }
    return false;
}

} // namespace formalrnm::ir
