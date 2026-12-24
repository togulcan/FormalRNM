// SPDX-License-Identifier: MIT
//
// Rewrites signal references after signals were removed or reordered.
#pragma once

#include "expr.hpp"

#include <optional>
#include <unordered_map>
#include <vector>

namespace formalrnm::ir {

class SignalRemapper {
public:
    /// `newId[old]` is the new id of a signal, or nullopt if the signal was removed.
    explicit SignalRemapper(const std::vector<std::optional<SignalId>>& newId) : newId_(newId) {}

    /// Returns `e` with every reference renumbered. Shared subexpressions stay shared, also between
    /// calls. Throws std::logic_error on a reference to a removed signal.
    ExprPtr remap(const ExprPtr& e);

private:
    ExprPtr remapNode(const ExprPtr& e);

    const std::vector<std::optional<SignalId>>& newId_;
    // Keyed by address, so the expressions passed in must stay alive: `roots_` owns them.
    std::unordered_map<const Expr*, ExprPtr> memo_;
    std::vector<ExprPtr> roots_;
};

} // namespace formalrnm::ir
