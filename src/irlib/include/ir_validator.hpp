// SPDX-License-Identifier: MIT
//
// Structural, sort, and combinational-loop validator for TransitionSystem IR.
#pragma once

#include "transition_system.hpp"

#include <stdexcept>
#include <string>
#include <vector>

namespace formalrnm::ir {

/// Raised when a TransitionSystem violates IR structural, sort, or acyclicity invariants.
class IrValidationError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Validates a TransitionSystem for structural, sort, and combinational-loop invariants.
class IrValidator {
public:
    explicit IrValidator(const TransitionSystem& ts);

    /// Returns a list of all validation errors (empty if valid).
    std::vector<std::string> validate() const;

    /// Throws IrValidationError if the transition system has any validation error.
    void validateOrThrow() const;

private:
    const TransitionSystem& ts_;
};

/// Validates `ts` and returns all error messages (empty iff valid).
std::vector<std::string> validate(const TransitionSystem& ts);

/// Validates `ts` and throws `IrValidationError` if any invariant is violated.
void validateOrThrow(const TransitionSystem& ts);

} // namespace formalrnm::ir
