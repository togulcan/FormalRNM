// SPDX-License-Identifier: MIT
//
// Recognizes the reset branch of a clocked process: `if (!rst_n) ... else ...`.
#pragma once

#include "convert_context.hpp"

namespace slang::ast {
class BinaryExpression;
class Expression;
class Statement;
} // namespace slang::ast

namespace formalrnm::frontend {

class ResetMatcher {
public:
    explicit ResetMatcher(const ConvertContext& ctx) : ctx_(ctx) {}

    /// The statement that `body` executes while the given reset is active, or null if `body` does
    /// not start with a test of exactly this signal and polarity.
    const slang::ast::Statement* findBranch(const slang::ast::Statement& body, ir::SignalId reset,
                                            bool activeLow) const;

private:
    bool matches(const slang::ast::Expression& cond, ir::SignalId reset, bool activeLow) const;
    /// Matches `sig == 1'b0` and the like, where `inverted` counts surrounding negations.
    bool matchesComparison(const slang::ast::BinaryExpression& cmp, ir::SignalId reset,
                           bool activeLow, bool inverted) const;
    bool refersTo(const slang::ast::Expression& expr, ir::SignalId reset) const;

    const ConvertContext& ctx_;
};

} // namespace formalrnm::frontend
