// SPDX-License-Identifier: MIT
//
// Evaluation of IR expressions that contain no signals.
#pragma once

#include "expr.hpp"

#include <cstdint>
#include <optional>

namespace formalrnm::frontend {

/// The bits of a constant bit-vector expression, or nullopt if it depends on a signal, is wider
/// than 64 bits, or divides by zero.
std::optional<uint64_t> evalConstBits(const ir::ExprPtr& e);
/// The same as a number, according to the signedness of the expression.
std::optional<int64_t> evalConstInt(const ir::ExprPtr& e);

} // namespace formalrnm::frontend
