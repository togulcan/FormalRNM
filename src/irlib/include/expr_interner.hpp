// SPDX-License-Identifier: MIT
//
// Hash-consing: structurally identical expressions share one node.
#pragma once

#include "expr.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

/// Canonical unique-table interner for IR expressions.
/// Structurally identical subexpressions share a single `ExprPtr` instance,
/// enabling O(1) structural equality and maximizing memoization hits in COI
/// pruning and SMT encoding.
class ExprInterner {
public:
    /// Recursively interns `e` and all of its children.
    ExprPtr intern(const ExprPtr& e);

    /// Constructs (or retrieves the canonical existing instance of) a node whose
    /// `args` are already interned.
    ExprPtr make(Op op, Sort sort, std::vector<ExprPtr> args = {}, Expr::Payload payload = {});

    ExprPtr makeBV(std::vector<bool> bitsLsbFirst, bool isSigned = false);
    ExprPtr makeBV(uint64_t value, uint32_t width, bool isSigned = false);
    ExprPtr makeReal(std::string text);
    ExprPtr makeVar(SignalId id, Sort sort);
    ExprPtr makeExtract(ExprPtr a, uint32_t hi, uint32_t lo);

    size_t uniqueCount() const { return table_.size(); }

private:
    struct NodeKey {
        Op op;
        Sort sort;
        Expr::Payload payload;
        std::vector<const Expr*> args;

        bool operator==(const NodeKey&) const = default;
    };

    struct NodeKeyHash {
        size_t operator()(const NodeKey& k) const noexcept;
    };

    ExprPtr internNode(const ExprPtr& e);

    std::unordered_map<NodeKey, ExprPtr, NodeKeyHash> table_;
    // Keyed by address, so the expressions passed in must stay alive: `roots_` owns them.
    std::unordered_map<const Expr*, ExprPtr> visited_;
    std::vector<ExprPtr> roots_;
};

} // namespace formalrnm::ir
