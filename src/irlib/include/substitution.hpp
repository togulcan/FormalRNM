// SPDX-License-Identifier: MIT
//
// Replaces references to signals in expressions.
#pragma once

#include "expr.hpp"

#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace formalrnm::ir {

/// Subexpressions that are shared stay shared, also between several calls of `apply`.
class Substitution {
public:
    /// Returns what replaces a signal, or null to keep the reference.
    using Lookup = std::function<ExprPtr(SignalId)>;

    explicit Substitution(Lookup lookup) : lookup_(std::move(lookup)) {}

    /// The result is null if `e` is.
    ExprPtr apply(const ExprPtr& e);

private:
    ExprPtr rewrite(const ExprPtr& e);

    Lookup lookup_;
    std::unordered_map<const Expr*, ExprPtr> done_;
    std::vector<ExprPtr> keepAlive_; ///< `done_` is keyed by address.
};

} // namespace formalrnm::ir
