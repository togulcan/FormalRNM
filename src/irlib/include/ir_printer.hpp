// SPDX-License-Identifier: MIT
//
// Pretty-printer for FormalRNM IR expressions and transition systems.
#pragma once

#include "expr.hpp"
#include "transition_system.hpp"

#include <iosfwd>
#include <string>

namespace formalrnm::ir {

class IrPrinter {
public:
    explicit IrPrinter(const TransitionSystem& ts);

    std::string formatExpr(const ExprPtr& e) const;
    std::string dump() const;

    static const char* opName(Op op);

private:
    void printExpr(std::ostream& os, const ExprPtr& e) const;

    const TransitionSystem& ts_;
};

/// Pretty-prints an expression (for debugging and `--dump-ir`).
std::string toString(const TransitionSystem& ts, const ExprPtr& e);

/// Pretty-prints the whole transition system.
std::string dump(const TransitionSystem& ts);

} // namespace formalrnm::ir
