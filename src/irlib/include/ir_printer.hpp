// SPDX-License-Identifier: MIT
//
// Pretty-printer for FormalRNM IR expressions and transition systems.
#pragma once

#include "expr.hpp"
#include "transition_system.hpp"

#include <cstddef>
#include <string>

namespace formalrnm::ir {

class IrPrinter {
public:
    explicit IrPrinter(const TransitionSystem& ts);

    /// Subexpressions are shared, so written out in full an expression can be exponentially larger
    /// than it is in memory. Above `kMaxInlineNodes` nodes, shared parts are therefore printed
    /// once, as definitions that follow the expression: `(%1 + %1) where %1 = (a * b)`.
    std::string formatExpr(const ExprPtr& e) const;
    static constexpr size_t kMaxInlineNodes = 2000;

    std::string dump() const;

    static const char* opName(Op op);

private:
    const TransitionSystem& ts_;
};

/// Pretty-prints an expression (for debugging and `--dump-ir`).
std::string toString(const TransitionSystem& ts, const ExprPtr& e);

/// Pretty-prints the whole transition system.
std::string dump(const TransitionSystem& ts);

} // namespace formalrnm::ir
