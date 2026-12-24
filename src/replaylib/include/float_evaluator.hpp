// SPDX-License-Identifier: MIT
//
// Evaluation of expressions as a simulator does it: bits exactly, reals as 64-bit floating point.
#pragma once

#include "expr.hpp"

#include <optional>
#include <unordered_map>
#include <variant>
#include <vector>

namespace formalrnm::replay {

/// Bits (LSB first), a real, or `std::monostate` for a value that cannot be told.
using Value = std::variant<std::monostate, std::vector<bool>, double>;

/// Whether any bit is set, or nullopt if the value is unknown.
std::optional<bool> truth(const Value& v);

/// Evaluates expressions over one set of signal values, and each shared subexpression once.
///
/// A result is unknown only if it depends on an unknown value (`unknown && 0` does not), on a
/// division of integers by zero, on a division of integers above 64 bits, or on the conversion of
/// an infinity to an integer. A division of reals by zero gives an infinity.
class FloatEvaluator {
public:
    /// `signals` is indexed by signal id and must outlive the evaluator. A value may be filled in
    /// as long as no expression that reads it has been evaluated.
    explicit FloatEvaluator(const std::vector<Value>& signals) : signals_(signals) {}

    /// The result stays valid as long as the evaluator and `signals`, even if `e` is a temporary.
    const Value& eval(const ir::ExprPtr& e);

private:
    Value compute(const ir::Expr& e);
    Value logic(const ir::Expr& e);
    Value concat(const ir::Expr& e);

    const std::vector<Value>& signals_;
    /// Owns its keys: a new expression could otherwise get the address of a freed one, and with it
    /// the wrong result.
    std::unordered_map<ir::ExprPtr, Value> memo_;
};

} // namespace formalrnm::replay
