// SPDX-License-Identifier: MIT
//
// IR for SystemVerilog operators whose operands are already converted.
#pragma once

#include "transition_system.hpp"

namespace slang::ast {
enum class BinaryOperator;
enum class UnaryOperator;
} // namespace slang::ast

namespace formalrnm::frontend {

/// Converts an operand to the type its expression context imposes on it. IEEE 1800 §11.8.2: the
/// operand takes the context's signedness first, so it is sign-extended only if the *context* is
/// signed (`u16 >= s8` zero-extends `s8`). An assignment or cast (`coerceSort`) instead extends
/// by the operand's own signedness.
ir::ExprPtr propagateSort(const ir::ExprPtr& e, const ir::Sort& target);

ir::ExprPtr buildUnaryOp(slang::ast::UnaryOperator op, const ir::ExprPtr& a);
/// Aligns the operands to a common type first. Handles all operators except `**` and the wildcard
/// comparisons, which depend on the syntax of their right operand.
ir::ExprPtr buildBinaryOp(const ir::TransitionSystem& ts, slang::ast::BinaryOperator op,
                          const ir::ExprPtr& l, const ir::ExprPtr& r);

} // namespace formalrnm::frontend
